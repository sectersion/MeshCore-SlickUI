#include "UITask.h"
#include <helpers/TxtDataHelpers.h>
#include "target.h"
#include <time.h>
#include <RTClib.h>
#ifdef ENABLE_WIFI_INTERFACE
  #include <WiFi.h>
#endif

#ifndef AUTO_OFF_MILLIS
  #define AUTO_OFF_MILLIS     15000   // 15 seconds
#endif
#define BOOT_SCREEN_MILLIS   3000   // 3 seconds

#ifdef PIN_STATUS_LED
#define LED_ON_MILLIS     20
#define LED_ON_MSG_MILLIS 200
#define LED_CYCLE_MILLIS  4000
#endif

#define LONG_PRESS_MILLIS   1200

// Used both for recent adverts and discovered nodes
#ifndef UI_RECENT_LIST_SIZE
  #define UI_RECENT_LIST_SIZE 4
#endif

#if UI_HAS_JOYSTICK || UI_HAS_ROTARY_INPUT
  #define PRESS_LABEL "press Enter"
#else
  #define PRESS_LABEL "long press"
#endif

// Copied from simple_repeater
#define CTL_TYPE_NODE_DISCOVER_REQ      0x80
#define CTL_TYPE_NODE_DISCOVER_RESP     0x90

#include "icons.h"
#include "Slick.h"

#define MIN_VALID_RTC_EPOCH 1735689600UL   // 2025-01-01 00:00:00 UTC
#ifndef UI_MSG_PREVIEW_SIZE
  #define UI_MSG_PREVIEW_SIZE 78
#endif
#define SLICK_PAGES 4

// ---- portrait splash ----
class SplashScreen : public UIScreen {
  UITask* _task;
  unsigned long dismiss_after;
  char _version_info[12];
  const char* _build_date;

  char _name[16];

public:
  SplashScreen(UITask* task, const char* ver, const char* build_date, const char* name) : _task(task) {
    StrHelper::strncpy(_name, name, sizeof(_name));
    const char *dash = strchr(ver, '-');
    int len = dash ? dash - ver : strlen(ver);
    if (len >= (int)sizeof(_version_info)) len = sizeof(_version_info) - 1;
    memcpy(_version_info, ver, len);
    _version_info[len] = 0;
    _build_date = build_date;
    dismiss_after = millis() + BOOT_SCREEN_MILLIS;
  }

  int render(DisplayDriver& display) override {
    using namespace slick;
    ink(display);
    textC(display, W / 2, 78, "MESHCORE", 2);
    rule(display, 100);
    textC(display, W / 2, 108, "meshcore.io");
    textC(display, W / 2, 140, _name);
    textC(display, W / 2, 160, _version_info);
    textC(display, W / 2, 174, _build_date);
    textC(display, W / 2, 206, "starting radio");
    return 1000;
  }

  void poll() override {
    if (millis() >= dismiss_after) _task->gotoHomeScreen();
  }
};

// ---- constant status card ----
struct SlickMsg {
  char from[24];
  char text[64];
  uint32_t ts;
  uint8_t hops;
};

struct SlickNode {
  char name[20];
  int8_t rssi;
  uint32_t ts;
};

static int battPercent(uint16_t mv) {
#ifndef BATT_MIN_MILLIVOLTS
  #define BATT_MIN_MILLIVOLTS 3000
#endif
#ifndef BATT_MAX_MILLIVOLTS
  #define BATT_MAX_MILLIVOLTS 4200
#endif
  int pct = ((int)mv - BATT_MIN_MILLIVOLTS) * 100 / (BATT_MAX_MILLIVOLTS - BATT_MIN_MILLIVOLTS);
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  return pct;
}

static void ageStr(char* buf, size_t n, uint32_t now, uint32_t then) {
  uint32_t s = (now > then && now - then < 60UL * 60 * 24 * 365) ? now - then : 0;
  if (s < 60) snprintf(buf, n, "%lus", (unsigned long)s);
  else if (s < 3600) snprintf(buf, n, "%lum", (unsigned long)(s / 60));
  else if (s < 86400) snprintf(buf, n, "%luh", (unsigned long)(s / 3600));
  else snprintf(buf, n, "%lud", (unsigned long)(s / 86400));
}

// ---- the face it keeps while powered down ----
class PowerOffScreen : public UIScreen {
  char _name[16];

public:
  PowerOffScreen(const char* name) { StrHelper::strncpy(_name, name, sizeof(_name)); }

  int render(DisplayDriver& display) override {
    using namespace slick;
    ink(display);
    meshGlyph(display, W / 2, 64, 34, 18);
    nameBlock(display, 104, _name);
    rule(display, 136);
    badge(display, 146, "POWERED OFF");
    textC(display, W / 2, 188, "press reset to start");
    textC(display, W / 2, 204, "meshcore.io");
    return 5000;
  }
};

class HomeScreen : public UIScreen {
  enum Page : uint8_t { PG_HOME, PG_MESSAGES, PG_RADIO, PG_NODES, PG_MENU, PG_COUNT };

  UITask* _task;
  mesh::RTCClock* _rtc;
  SensorManager* _sensors;
  NodePrefs* _node_prefs;

  uint8_t _page;
  uint8_t _menu_sel;
  bool _full_refresh;

  SlickMsg msgs[4];
  int msg_head;      // index of newest
  int msg_count;
  SlickNode heard[4];
  int heard_head;
  int heard_count;

#if UI_DISCOVER_SCREEN
  DiscoveredNode discovered[DISCOVERED_NODES_TABLE_SIZE];
  uint32_t disc_node_req_tag = 0;
  uint32_t disc_nodes_count = 0;
  uint32_t discovery_req_time = 0;
#endif

  void statusCard(DisplayDriver& d) {
    using namespace slick;
    char buf[26];
    int pct = battPercent(_task->getBattMilliVolts());

    rframe(d, 4, STATUS_Y, W - 8, STATUS_H, 4);

    char name[16];
    clip(name, sizeof(name), _node_prefs->node_name, 13);
    text(d, 10, 190, name);
    snprintf(buf, sizeof(buf), "%d%%", pct);
    textR(d, 112, 190, buf);

    rframe(d, 10, 203, 48, 8, 4);
    ink(d);
    int fw = (46 * pct) / 100;
    if (fw < 2) fw = 2;
    rrect(d, 11, 204, fw, 6, 3);

#ifdef ENABLE_WIFI_INTERFACE
    IPAddress ip = WiFi.localIP();
    snprintf(buf, sizeof(buf), "IP %d.%d.%d.%d", ip[0], ip[1], ip[2], ip[3]);
#else
    uint32_t up = millis() / 1000;
    snprintf(buf, sizeof(buf), "UP %luh %02lum", (unsigned long)(up / 3600), (unsigned long)((up / 60) % 60));
#endif
    text(d, 10, 218, buf);

    uint32_t pin = _task->getBLEPin();
    if (pin) {
      snprintf(buf, sizeof(buf), "PIN %lu", (unsigned long)pin);
      text(d, 10, 232, buf);
      textR(d, 112, 232, _task->hasConnection() ? "LINK" : "BT");
    } else {
      text(d, 10, 232, _task->hasConnection() ? "linked" : "unlinked");
    }
  }

  void renderHome(DisplayDriver& d) {
    using namespace slick;
    static const char* const WD[] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
    static const char* const MO[] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};

    head(d, "HOME", "1/4");

    char time_str[8] = "-:--";
    char date_str[16] = "no clock";
    uint32_t raw = _rtc->getCurrentTime();
    if (raw >= MIN_VALID_RTC_EPOCH) {
      uint32_t local = (uint32_t)((int64_t)raw + (int64_t)(_node_prefs->tz_offset * 3600.0f));
      DateTime dt(local);
      snprintf(time_str, sizeof(time_str), "%02d:%02d", dt.hour(), dt.minute());
      snprintf(date_str, sizeof(date_str), "%s %d %s", WD[dt.dayOfTheWeek()], dt.day(), MO[dt.month() - 1]);
    }
    numberC(d, W / 2, 14, time_str);
    textC(d, W / 2, 56, date_str);

    int unread = _task->getMsgCount();
    char bdg[16];
    snprintf(bdg, sizeof(bdg), "%d UNREAD", unread);
    slick::badge(d, 68, unread ? bdg : "ALL READ");

    rule(d, 90);

    char v1[8], v2[8], v3[8], v4[10];
    snprintf(v1, sizeof(v1), "%d", _task->getMesh()->getNumContacts());
    int rssi = (int)radio_driver.getLastRSSI();
    snprintf(v2, sizeof(v2), "%d", rssi);
    snprintf(v3, sizeof(v3), "%.2f", _task->getBattMilliVolts() / 1000.0f);
    uint32_t up = millis() / 1000;
    snprintf(v4, sizeof(v4), "%dh%02d", (int)(up / 3600), (int)((up / 60) % 60));

    text(d, M, 98, v1, 2);  text(d, M, 116, "NODES");
    text(d, 62, 98, v2, 2); text(d, 62, 116, "RX dBm");
    text(d, M, 134, v3, 2); text(d, M, 152, "VOLTS");
    text(d, 62, 134, v4, 2); text(d, 62, 152, "UPTIME");

    rule(d, 166);
    char ev[26];
    if (msg_count > 0) {
      char age[8];
      ageStr(age, sizeof(age), raw, msgs[msg_head].ts);
      snprintf(ev, sizeof(ev), "%s %s", msgs[msg_head].from, age);
    } else if (heard_count > 0) {
      char age[8];
      ageStr(age, sizeof(age), raw, heard[heard_head].ts);
      snprintf(ev, sizeof(ev), "%s %s", heard[heard_head].name, age);
    } else {
      snprintf(ev, sizeof(ev), "quiet");
    }
    textC(d, W / 2, 170, ev);
  }

  void renderMessages(DisplayDriver& d) {
    using namespace slick;
    head(d, "MESSAGES", "2/4");
    if (msg_count == 0) {
      textC(d, W / 2, 40, "no messages yet");
      rule(d, 60);
      return;
    }
    SlickMsg* m = &msgs[msg_head];
    char who[18];
    clip(who, sizeof(who), m->from, 10);
    text(d, M, 14, who, 2);
    char age[8];
    ageStr(age, sizeof(age), _rtc->getCurrentTime(), m->ts);
    textR(d, W - M, 18, age);

    char meta[26];
    snprintf(meta, sizeof(meta), "%d hops", (int)m->hops);
    text(d, M, 36, meta);
    snprintf(meta, sizeof(meta), "%d dBm", (int)radio_driver.getLastRSSI());
    textR(d, W - M, 36, meta);

    rule(d, 48);

    char body[70];
    clip(body, sizeof(body), m->text, 60);
    text(d, M, 54, body);   // wraps at the panel width
    (void)body;

    if (msg_count > 1) {
      rule(d, 122);
      char buf[26];
      snprintf(buf, sizeof(buf), "%d more waiting", msg_count - 1);
      text(d, M, 128, buf);
      for (int i = 1; i < msg_count && i < 3; i++) {
        SlickMsg* p = &msgs[(msg_head + 4 - i) % 4];
        char n2[18];
        clip(n2, sizeof(n2), p->from, 12);
        text(d, M, 146 + (i - 1) * 16, n2);
        char a2[8];
        ageStr(a2, sizeof(a2), _rtc->getCurrentTime(), p->ts);
        textR(d, W - M, 146 + (i - 1) * 16, a2);
      }
    }
  }

  void renderRadio(DisplayDriver& d) {
    using namespace slick;
    head(d, "RADIO", "3/4");
    char buf[26];

    text(d, M, 12, "LAST RX");
    int rssi = (int)radio_driver.getLastRSSI();
    snprintf(buf, sizeof(buf), "%d", rssi);
    numberSm(d, M, 24, buf);
    text(d, M, 52, "dBm");

    snprintf(buf, sizeof(buf), "SNR %.1f", radio_driver.getLastSNR());
    textR(d, W - M, 24, buf);
    if (heard_count > 0) {
      char age[8];
      ageStr(age, sizeof(age), _rtc->getCurrentTime(), heard[heard_head].ts);
      textR(d, W - M, 38, age);
    }
    snprintf(buf, sizeof(buf), "%d hops", heard_count > 0 ? 1 : 0);
    textR(d, W - M, 52, buf);

    rule(d, 74);

    snprintf(buf, sizeof(buf), "%.3f MHz", (double)_node_prefs->freq);
    text(d, M, 80, buf);
    snprintf(buf, sizeof(buf), "SF%d BW%.0f", (int)_node_prefs->sf, (double)_node_prefs->bw);
    text(d, M, 94, buf);
    snprintf(buf, sizeof(buf), "%d dBm", (int)_node_prefs->tx_power_dbm);
    text(d, M, 108, buf);
    snprintf(buf, sizeof(buf), "noise %d", (int)radio_driver.getNoiseFloor());
    textR(d, W - M, 108, buf);

    // SNR meter: -20 .. +12 dB across 11 rounded segments
    int filled = (int)(((radio_driver.getLastSNR() + 20.0f) / 32.0f) * 11.0f + 0.5f);
    if (filled < 0) filled = 0;
    if (filled > 11) filled = 11;
    for (int i = 0; i < 11; i++) {
      int x = M + i * 10;
      if (i < filled) { ink(d); rrect(d, x, 126, 8, 10, 5); }
      else rframe(d, x, 126, 8, 10, 5);
    }
    text(d, M, 146, "hold: menu");
  }

  void renderNodes(DisplayDriver& d) {
    using namespace slick;
    head(d, "NODES", "4/4");
    char buf[26];
    snprintf(buf, sizeof(buf), "%d", _task->getMesh()->getNumContacts());
    number(d, M, 14, buf);
    text(d, M + 50, 22, "contacts");
    snprintf(buf, sizeof(buf), "%d heard", heard_count);
    text(d, M + 50, 34, buf);
    text(d, M, 62, "this session");

    rule(d, 76);

    int y = 84;
    for (int i = 0; i < heard_count && i < 4; i++) {
      SlickNode* n = &heard[(heard_head + 4 - i) % 4];
      char nm[16];
      clip(nm, sizeof(nm), n->name, 12);
      text(d, M, y, nm);
      snprintf(buf, sizeof(buf), "%d", (int)n->rssi);
      textR(d, W - M, y, buf);
      rule(d, y + 12);
      y += 20;
    }
    if (heard_count == 0) textC(d, W / 2, y + 6, "nothing heard yet");

    text(d, M, 168, "hold: menu");
  }

  void renderMenu(DisplayDriver& d) {
    using namespace slick;
    head(d, "MENU", "hold");
    const char* items[4] = {"Send advert", "Discover", "Bluetooth", "Hibernate"};
    for (int i = 0; i < 4; i++) {
      int y = 22 + i * 26;
      if (i == _menu_sel) {
        ink(d);
        capsule(d, 4, y - 5, W - 8, 21);
        paper(d);
        text(d, 12, y, items[i]);
        textR(d, 110, y, "run");
        ink(d);
      } else {
        text(d, 12, y, items[i]);
      }
    }
    rule(d, 130);
    text(d, M, 136, "click: next");
    text(d, M, 148, "hold: run");
    text(d, M, 160, "double: back");
  }

  void sendAdvert() {
    mesh::Packet* pkt;
    if (_node_prefs->advert_loc_policy == ADVERT_LOC_NONE) {
      pkt = _task->getMesh()->createSelfAdvert(_node_prefs->node_name);
    } else {
      pkt = _task->getMesh()->createSelfAdvert(_node_prefs->node_name, sensors.node_lat, sensors.node_lon);
    }
    if (pkt) {
      _task->getMesh()->sendZeroHop(pkt);
      _task->showAlert("Advert sent!", 1000);
      _task->notify(UIEventType::ack);
    }
  }

  void runMenu() {
    switch (_menu_sel) {
      case 0: sendAdvert(); break;
      case 1:
#if UI_DISCOVER_SCREEN
        if (sendDiscoverRequest()) _task->showAlert("discovering", 1500);
#endif
        break;
      case 2:
#ifdef BLE_PIN_CODE
        if (_task->isBluetoothEnabled()) _task->disableBluetooth(); else _task->enableBluetooth();
        _task->showAlert(_task->isBluetoothEnabled() ? "BT on" : "BT off", 1200);
#endif
        break;
      case 3: _task->shutdown(); break;
    }
    _page = PG_HOME;
  }

public:
  HomeScreen(UITask* task, mesh::RTCClock* rtc, SensorManager* sensors, NodePrefs* node_prefs)
      : _task(task), _rtc(rtc), _sensors(sensors), _node_prefs(node_prefs),
        _page(PG_HOME), _menu_sel(0), _full_refresh(false), msg_head(0), msg_count(0), heard_head(0), heard_count(0) {}

  void requestFullRefresh() { _full_refresh = true; }

  void addMessage(uint8_t hops, const char* from, const char* text) {
    msg_head = (msg_head + 1) % 4;
    if (msg_count < 4) msg_count++;
    SlickMsg* m = &msgs[msg_head];
    StrHelper::strncpy(m->from, from, sizeof(m->from));
    StrHelper::strncpy(m->text, text, sizeof(m->text));
    m->ts = _rtc->getCurrentTime();
    m->hops = hops == 0xFF ? 0 : hops;
  }

  void addToRecents(ContactInfo& contact) {
    heard_head = (heard_head + 1) % 4;
    if (heard_count < 4) heard_count++;
    SlickNode* n = &heard[heard_head];
    StrHelper::strncpy(n->name, contact.name, sizeof(n->name));
    n->rssi = (int8_t)radio_driver.getLastRSSI();
    n->ts = _rtc->getCurrentTime();
  }

#if UI_DISCOVER_SCREEN
  bool sendDiscoverRequest() {
    uint8_t cmd_bytes[6];
    cmd_bytes[0] = CTL_TYPE_NODE_DISCOVER_REQ | 1;
    cmd_bytes[1] = 0xFF;
    _task->getMesh()->getRNG()->random((uint8_t*)&disc_node_req_tag, 4);
    memcpy(&cmd_bytes[2], &disc_node_req_tag, 4);
    disc_nodes_count = 0;
    mesh::Packet* req = _task->getMesh()->createControlData(cmd_bytes, sizeof(cmd_bytes));
    if (req) {
      _task->getMesh()->sendZeroHop(req);
      discovery_req_time = millis();
      return true;
    }
    return false;
  }

  void handleDiscoverResponse(const mesh::Packet* packet) {
    if (disc_nodes_count < DISCOVERED_NODES_TABLE_SIZE && memcmp(&packet->payload[2], &disc_node_req_tag, 4) == 0) {
      auto d = &discovered[disc_nodes_count++];
      memcpy(d->pubkey_prefix, &packet->payload[6], 8);
      d->type = packet->payload[0] & 0xF;
      d->snr_out = ((int8_t)packet->payload[1]) / 4.0;
      d->snr_in = radio_driver.getLastSNR();
      ContactInfo* c = _task->getMesh()->lookupContactByPubKey(&packet->payload[6], 8);
      heard_head = (heard_head + 1) % 4;
      if (heard_count < 4) heard_count++;
      SlickNode* n = &heard[heard_head];
      if (c != NULL) StrHelper::strncpy(n->name, c->name, sizeof(n->name));
      else mesh::Utils::toHex(n->name, d->pubkey_prefix, 4);
      n->rssi = (int8_t)radio_driver.getLastRSSI();
      n->ts = _rtc->getCurrentTime();
    }
  }
#endif

  int render(DisplayDriver& display) override {
    if (_full_refresh) {
      display.forceFullRefresh();
      _full_refresh = false;
    }
    slick::ink(display);
    switch (_page) {
      case PG_HOME: renderHome(display); break;
      case PG_MESSAGES: renderMessages(display); break;
      case PG_RADIO: renderRadio(display); break;
      case PG_NODES: renderNodes(display); break;
      case PG_MENU: renderMenu(display); break;
    }
    statusCard(display);
    return 5000;
  }

  bool handleInput(char c) override {
    if (_page == PG_MENU) {
      if (c == KEY_NEXT) { _menu_sel = (_menu_sel + 1) % 4; return true; }
      if (c == KEY_PREV) { _page = PG_HOME; return true; }
      if (c == KEY_ENTER) { runMenu(); return true; }
      return true;
    }
    if (c == KEY_NEXT) {
      _page = (_page + 1) % PG_MENU;
      return true;
    }
    if (c == KEY_PREV) {
      _page = (_page + PG_MENU - 1) % PG_MENU;
      return true;
    }
    if (c == KEY_ENTER) {
      _page = PG_MENU;
      _menu_sel = 0;
      return true;
    }
    return false;
  }

  void poll() override {}
};

// ---- the face the panel keeps while the radio sleeps ----
class SleepScreen : public UIScreen {
  UITask* _task;
  mesh::RTCClock* _rtc;
  NodePrefs* _node_prefs;

  char _ver[12];

public:
  SleepScreen(UITask* task, mesh::RTCClock* rtc, NodePrefs* prefs, const char* ver) : _task(task), _rtc(rtc), _node_prefs(prefs) {
    const char* dash = strchr(ver, '-');
    int len = dash ? dash - ver : strlen(ver);
    if (len >= (int)sizeof(_ver)) len = sizeof(_ver) - 1;
    memcpy(_ver, ver, len);
    _ver[len] = 0;
  }

  int render(DisplayDriver& display) override {
    using namespace slick;
    static const char* const WD[] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
    static const char* const MO[] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
    ink(display);

    char name[22];
    clip(name, sizeof(name), _node_prefs->node_name, 19);
    nameBlock(display, 2, name);

    rframe(display, 4, 24, W - 8, 216, 4);

    char time_str[8] = "-:--";
    char date_str[16] = "";
    uint32_t raw = _rtc->getCurrentTime();
    if (raw >= MIN_VALID_RTC_EPOCH) {
      uint32_t local = (uint32_t)((int64_t)raw + (int64_t)(_node_prefs->tz_offset * 3600.0f));
      DateTime dt(local);
      snprintf(time_str, sizeof(time_str), "%02d:%02d", dt.hour(), dt.minute());
      snprintf(date_str, sizeof(date_str), "%s %d %s", WD[dt.dayOfTheWeek()], dt.day(), MO[dt.month() - 1]);
    }
    numberC(display, W / 2, 40, time_str);
    textC(display, W / 2, 84, date_str);

    int unread = _task->getMsgCount();
    char badge_txt[16];
    snprintf(badge_txt, sizeof(badge_txt), "%d UNREAD", unread);
    badge(display, 100, unread ? badge_txt : "ALL READ");

    rule(display, 126);
    textC(display, W / 2, 136, _ver);

    rframe(display, 10, 158, 48, 8, 4);
    ink(display);
    int fw2 = (46 * battPercent(_task->getBattMilliVolts())) / 100;
    if (fw2 < 2) fw2 = 2;
    rrect(display, 11, 159, fw2, 6, 3);

    textC(display, W / 2, 214, "click: wake");
    return 5000;
  }
};

class MsgPreviewScreen : public UIScreen {
  UITask* _task;
  mesh::RTCClock* _rtc;

  struct MsgEntry {
    uint32_t timestamp;
    char origin[62];
    char msg[UI_MSG_PREVIEW_SIZE];
  };
  #define MAX_UNREAD_MSGS   32
  int num_unread;
  int head = MAX_UNREAD_MSGS - 1; // index of latest unread message
  MsgEntry unread[MAX_UNREAD_MSGS];

public:
  MsgPreviewScreen(UITask* task, mesh::RTCClock* rtc) : _task(task), _rtc(rtc) { num_unread = 0; }

  void addPreview(uint8_t path_count, const char* from_name, const char* msg) {
    head = (head + 1) % MAX_UNREAD_MSGS;
    if (num_unread < MAX_UNREAD_MSGS) num_unread++;

    auto p = &unread[head];
    p->timestamp = _rtc->getCurrentTime();
    if (path_count == 0xFF) {
      snprintf(p->origin, sizeof(p->origin), "(D) %s:", from_name);
    } else {
      snprintf(p->origin, sizeof(p->origin), "(%d) %s:", (uint32_t) path_count, from_name);
    }
    StrHelper::strncpy(p->msg, msg, sizeof(p->msg));
  }

  int render(DisplayDriver& display) override {
    char tmp[16];
    display.setCursor(0, 0);
    display.setTextSize(1);
    display.setColor(UIColor::corp_blue);
    sprintf(tmp, "Unread: %d", num_unread);
    display.print(tmp);

    auto p = &unread[head];

    int secs = _rtc->getCurrentTime() - p->timestamp;
    if (secs < 60) {
      sprintf(tmp, "%ds", secs);
    } else if (secs < 60*60) {
      sprintf(tmp, "%dm", secs / 60);
    } else {
      sprintf(tmp, "%dh", secs / (60*60));
    }
    display.setCursor(display.width() - display.getTextWidth(tmp) - 2, 0);
    display.print(tmp);

    display.drawRect(0, 11, display.width(), 1);  // horiz line

    display.setCursor(0, 14);
    display.setColor(UIColor::secondary_txt);
    char filtered_origin[sizeof(p->origin)];
    display.translateUTF8ToBlocks(filtered_origin, p->origin, sizeof(filtered_origin));
    display.print(filtered_origin);

    display.setCursor(0, 25);
    display.setColor(UIColor::primary_txt);
    char filtered_msg[sizeof(p->msg)];
    display.translateUTF8ToBlocks(filtered_msg, p->msg, sizeof(filtered_msg));
    display.printWordWrap(filtered_msg, display.width());

    return display.isEink() ? 10000 : 1000; // 10 s for eink
  }

  bool handleInput(char c) override {
    if (c == KEY_NEXT || c == KEY_RIGHT) {
      head = (head + MAX_UNREAD_MSGS - 1) % MAX_UNREAD_MSGS;
      num_unread--;
      if (num_unread == 0) {
        _task->gotoHomeScreen();
      }
      return true;
    }
    if (c == KEY_ENTER) {
      num_unread = 0;  // clear unread queue
      _task->gotoHomeScreen();
      return true;
    }
    return false;
  }
};

void UITask::begin(DisplayDriver* display, SensorManager* sensors, NodePrefs* node_prefs, MultiSerialInterface* serial,
                   BaseChatMesh* mesh, uint32_t ble_pin, const char* ver, const char* build_date)
{
  _display = display;
  _sensors = sensors;
  _interfaceManager = serial;
  the_mesh = mesh;
  _ble_pin = ble_pin;

#if defined(PIN_USER_BTN)
  user_btn.begin();
#endif
#if defined(PIN_USER_BTN_ANA)
  analog_btn.begin();
#endif
#if defined(BACKLIGHT_BTN)
  backlight_btn.begin();
#endif

  _node_prefs = node_prefs;
  _auto_off = millis() + _node_prefs->ui_auto_off_delay * 1000;
  _backlight_off = millis() + _node_prefs->ui_backlight_delay * 1000;

  if (_display != NULL) {
    _display->turnOn(_node_prefs->ui_max_partial);
  }

#ifdef PIN_BUZZER
  buzzer.begin();
  buzzer.quiet(_node_prefs->buzzer_quiet);
  buzzer.startup();
#endif

#ifdef PIN_VIBRATION
  vibration.begin();
#endif

  ui_started_at = millis();
  _alert_expiry = 0;

  splash = new SplashScreen(this, ver, build_date, node_prefs->node_name);
  sleep_screen = new SleepScreen(this, &rtc_clock, node_prefs, ver);
  home = new HomeScreen(this, &rtc_clock, sensors, node_prefs);
  msg_preview = new MsgPreviewScreen(this, &rtc_clock);
  setCurrScreen(splash);
}

void UITask::showAlert(const char* text, int duration_millis) {
  strcpy(_alert, text);
  _alert_expiry = millis() + duration_millis;
}

void UITask::notify(UIEventType t) {
#if defined(PIN_BUZZER)
switch(t){
  case UIEventType::contactMessage:
    // gemini's pick
    buzzer.play("MsgRcv3:d=4,o=6,b=200:32e,32g,32b,16c7");
    break;
  case UIEventType::channelMessage:
    buzzer.play("kerplop:d=16,o=6,b=120:32g#,32c#");
    break;
  case UIEventType::ack:
    buzzer.play("ack:d=32,o=8,b=120:c");
    break;
  case UIEventType::roomMessage:
  case UIEventType::newContactMessage:
  case UIEventType::none:
  default:
    break;
}
#endif

#ifdef PIN_VIBRATION
  // Trigger vibration for all UI events except none
  if (t != UIEventType::none) {
    vibration.trigger();
  }
#endif
}

void UITask::onMessageRecv(mesh::Packet *pkt, const ContactInfo &from, uint8_t txt_type, uint32_t sender_timestamp, const char* text) {
  // we only want to show text messages on display, not cli data
  if (!(txt_type == TXT_TYPE_PLAIN || txt_type == TXT_TYPE_SIGNED_PLAIN)) return;

  uint8_t path_count = pkt->isRouteFlood() ? pkt->getPathHashCount() : 0xFF;
  ((MsgPreviewScreen *) msg_preview)->addPreview(path_count, from.name, text);
  ((HomeScreen *) home)->addMessage(path_count, from.name, text);
  setCurrScreen(msg_preview);

  if (_display != NULL) {
    if (!_display->isOn() && !hasConnection()) {
      _display->turnOn(_node_prefs->ui_max_partial);
    }
    if (_display->isOn()) {
      _auto_off = millis() + _node_prefs->ui_auto_off_delay * 1000;  // extend the auto-off timer
      _next_refresh = 100;  // trigger refresh
      if (_node_prefs->ui_backlight_on_msgs) {
        _backlight_off = millis() + _node_prefs->ui_backlight_delay * 1000;
      }
    }
  }

  if (!hasConnection()) {
    notify(UIEventType::contactMessage);
  }
}

void UITask::onChannelMessageRecv(mesh::Packet *pkt, ChannelDetails& channel_details, const char* text) {
  uint8_t path_count = pkt->isRouteFlood() ? pkt->getPathHashCount() : 0xFF;
  ((MsgPreviewScreen *) msg_preview)->addPreview(path_count, channel_details.name, text);
  ((HomeScreen *) home)->addMessage(path_count, channel_details.name, text);
  setCurrScreen(msg_preview);

  if (_display != NULL) {
    if (!_display->isOn() && !hasConnection()) {
      _display->turnOn(_node_prefs->ui_max_partial);
    }
    if (_display->isOn()) {
    _auto_off = millis() + _node_prefs->ui_auto_off_delay * 1000;  // extend the auto-off timer
    _next_refresh = 100;  // trigger refresh
    }
  }

  if (!hasConnection()) {
    notify(UIEventType::channelMessage);
  }
}

void UITask::onQueueSizeChanged(int msgcount) {
  _msgcount = msgcount;
  if (msgcount == 0) {
    gotoHomeScreen();
  }
}

void UITask::onDiscoveredContact(ContactInfo &contact, bool is_new, uint8_t path_len, const uint8_t* path) {
  if (!hasConnection()) {
    notify(UIEventType::newContactMessage);
  }

  ((HomeScreen *) home)->addToRecents(contact);
}

void UITask::onControlDataRecv(const mesh::Packet* packet) {
#if UI_DISCOVER_SCREEN
  if (packet->payload_len >= 14 && (packet->payload[0] & 0xF0) == CTL_TYPE_NODE_DISCOVER_RESP) {
    ((HomeScreen *) home)->handleDiscoverResponse(packet);
  }
#endif
}

void UITask::userLedHandler() {
#ifdef PIN_STATUS_LED
  int cur_time = millis();
  if (cur_time > next_led_change) {
    if (led_state == 0) {
      led_state = 1;
      if (_msgcount > 0) {
        last_led_increment = LED_ON_MSG_MILLIS;
      } else {
        last_led_increment = LED_ON_MILLIS;
      }
      next_led_change = cur_time + last_led_increment;
    } else {
      led_state = 0;
      next_led_change = cur_time + LED_CYCLE_MILLIS - last_led_increment;
    }
    digitalWrite(PIN_STATUS_LED, led_state == LED_STATE_ON);
  }
#endif
}

void UITask::setCurrScreen(UIScreen* c) {
  curr = c;
  _next_refresh = 100;
}

/*
  hardware-agnostic pre-shutdown activity should be done here
*/
void UITask::shutdown(bool restart){

  #ifdef PIN_BUZZER
  /* note: we have a choice here -
     we can do a blocking buzzer.loop() with non-deterministic consequences
     or we can set a flag and delay the shutdown for a couple of seconds
     while a non-blocking buzzer.loop() plays out in UITask::loop()
  */
  buzzer.shutdown();
  uint32_t buzzer_timer = millis(); // fail-safe shutdown
  while (buzzer.isPlaying() && (millis() - 2500) < buzzer_timer)
    buzzer.loop();

  #endif // PIN_BUZZER

  if (restart) {
    _board->reboot();
  } else {
    if (_display->isEink() && _display != NULL && _node_prefs != NULL) {
      // leave a designed face on the glass; the panel holds it with the power off
      if (!_display->isOn()) _display->turnOn(_node_prefs->ui_max_partial);
      PowerOffScreen off(_node_prefs->node_name);
      _display->startFrame();
      off.render(*_display);
      _display->endFrame();
      _display->turnOff(true);
    }
    // Power off board including radio, display, GPS and components
    _board->powerOff();
  }
}

bool UITask::isButtonPressed() const {
#ifdef PIN_USER_BTN
  return user_btn.isPressed();
#else
  return false;
#endif
}

void UITask::loop() {
  char c = 0;
#if UI_HAS_JOYSTICK
  int ev = user_btn.check();
  if (_locked) ev = handleLocked(ev, KEY_ENTER);
  if (ev == BUTTON_EVENT_CLICK) {
    c = checkDisplayOn(KEY_ENTER);
  } else if (ev == BUTTON_EVENT_LONG_PRESS) {
    c = handleLongPress(KEY_ENTER);  // REVISIT: could be mapped to different key code
  }
  ev = joystick_left.check();
  if (_locked) ev = handleLocked(ev, KEY_LEFT);
  if (ev == BUTTON_EVENT_CLICK) {
    c = checkDisplayOn(KEY_LEFT);
  } else if (ev == BUTTON_EVENT_LONG_PRESS) {
    c = handleLongPress(KEY_LEFT);
  }
  ev = joystick_right.check();
  if (_locked) ev = handleLocked(ev, KEY_RIGHT);
  if (ev == BUTTON_EVENT_CLICK) {
    c = checkDisplayOn(KEY_RIGHT);
  } else if (ev == BUTTON_EVENT_LONG_PRESS) {
    c = handleLongPress(KEY_RIGHT);
  }
  ev = back_btn.check();
  if (_locked && ev != BUTTON_EVENT_NONE
      && ev != BUTTON_EVENT_TRIPLE_CLICK) {   // buzzer toggle still works while locked
    checkDisplayOn(0);
    if (ev == BUTTON_EVENT_DOUBLE_CLICK) {   // unlock needs a joystick press within 3 sec
      _unlock_until = millis() + 3000;
      showAlert("Now press joystick", 3000);
    } else {
      showAlert("Locked: Menu x2", 1200);
    }
  } else if (ev == BUTTON_EVENT_DOUBLE_CLICK) {
    lockButtons(true);
  } else if (ev == BUTTON_EVENT_TRIPLE_CLICK) {
    c = handleTripleClick(KEY_SELECT);
  }
#elif defined(PIN_USER_BTN)
  int ev = user_btn.check();
  #ifdef UI_HAS_NAV_INPUT
  if (ev == BUTTON_EVENT_CLICK) {
    c = checkDisplayOn(KEY_ENTER);
  } else if (ev == BUTTON_EVENT_LONG_PRESS) {
    display.turnOff(true);
  } else if (ev == BUTTON_EVENT_DOUBLE_CLICK) {
    c = handleDoubleClick(KEY_SELECT);
  } else if (ev == BUTTON_EVENT_TRIPLE_CLICK) {
    c = handleTripleClick(KEY_SELECT);
  }
  #else
  if (ev == BUTTON_EVENT_CLICK) {
    c = checkDisplayOn(KEY_NEXT);
  } else if (ev == BUTTON_EVENT_LONG_PRESS) {
    c = handleLongPress(KEY_ENTER);
  } else if (ev == BUTTON_EVENT_DOUBLE_CLICK) {
    c = handleDoubleClick(KEY_PREV);
  } else if (ev == BUTTON_EVENT_TRIPLE_CLICK) {
    c = handleTripleClick(KEY_SELECT);
  }
  #endif  
#endif
#if defined(UI_HAS_ROTARY_INPUT)
  RotaryInputEvent rotaryEv = rotary_input.poll();
  if (c == 0 && _display != NULL) {
    if (rotaryEv == RotaryInputEvent::Next) {
      c = checkDisplayOn(KEY_NEXT);
    } else if (rotaryEv == RotaryInputEvent::Prev) {
      c = checkDisplayOn(KEY_PREV);
    }
  }
#endif
#if defined(PIN_USER_BTN_ANA)
  if (abs(millis() - _analogue_pin_read_millis) > 10) {
    int ev = analog_btn.check();
    if (ev == BUTTON_EVENT_CLICK) {
      c = checkDisplayOn(KEY_NEXT);
    } else if (ev == BUTTON_EVENT_LONG_PRESS) {
      c = handleLongPress(KEY_ENTER);
    } else if (ev == BUTTON_EVENT_DOUBLE_CLICK) {
      c = handleDoubleClick(KEY_PREV);
    } else if (ev == BUTTON_EVENT_TRIPLE_CLICK) {
      c = handleTripleClick(KEY_SELECT);
    }
    _analogue_pin_read_millis = millis();
  }
#endif
#if defined(DISP_BACKLIGHT) || defined(EXP_PIN_BACKLIGHT)
#if defined(BACKLIGHT_BTN)
  if (millis() > next_backlight_btn_check) {
    if (backlight_btn.isPressed()) {
      if (!_display->isOn()) {
        _display->turnOn(_node_prefs->ui_max_partial);
        _next_refresh = 0;
      }
      _auto_off = millis() + _node_prefs->ui_auto_off_delay * 1000;   // extend auto-off timer
      _backlight_off = millis() + _node_prefs->ui_backlight_delay * 1000; // extend auto_off for backlight
    }
    next_backlight_btn_check = millis() + 100;
  }
  int bev = backlight_btn.check();
  if (bev == BUTTON_EVENT_DOUBLE_CLICK) {
    _display->forceFullRefresh();
  } else if (bev == BUTTON_EVENT_TRIPLE_CLICK) {
    _display->turnOff(true);
    _backlight_off = 0;
  }
#endif

  bool backlight_state;
  if (_node_prefs->ui_backlight_delay == -1) {
    backlight_state = true;
  } else if (_node_prefs->ui_backlight_delay < -1) {
    backlight_state = false;
  } else if (_node_prefs->ui_backlight_delay == 0) {
    backlight_state = false;
    #ifdef BACKLIGHT_BTN
      backlight_state = backlight_btn.isPressed();
    #endif
  } else {
    backlight_state = (millis() < _backlight_off);
  }

#if defined(DISP_BACKLIGHT)
  digitalWrite(DISP_BACKLIGHT, backlight_state);
#elif defined(EXP_PIN_BACKLIGHT)
  expander.digitalWrite(EXP_PIN_BACKLIGHT, backlight_state);
#endif
#endif

  if (c != 0 && curr) {
    curr->handleInput(c);
    _auto_off = millis() + _node_prefs->ui_auto_off_delay * 1000;   // extend auto-off timer
    _next_refresh = 100;  // trigger refresh
  }

  userLedHandler();

#ifdef PIN_BUZZER
  if (buzzer.isQuiet() != (bool)_node_prefs->buzzer_quiet) buzzer.quiet(_node_prefs->buzzer_quiet);
  if (buzzer.isPlaying())  buzzer.loop();
#endif

  if (curr) curr->poll();

  if (_display != NULL && _display->isOn()) {
    if (millis() >= _next_refresh && curr) {
      _display->startFrame();
      int delay_millis = curr->render(*_display);
      if (millis() < _alert_expiry) {  // render alert popup
        _display->setTextSize(1);
        int y = _display->height() / 3;
        int p = _display->height() / 32;
        _display->setColor(UIColor::popup_bkg);
        _display->fillRect(p, y, _display->width() - p*2, y);
        _display->setColor(UIColor::popup_txt);  // draw box border
        _display->drawRect(p, y, _display->width() - p*2, y);
        _display->drawTextCentered(_display->width() / 2, y + p*3, _alert);
        _next_refresh = _alert_expiry;   // will need refresh when alert is dismissed
      } else {
        _next_refresh = millis() + delay_millis;
      }
      _display->endFrame();
    }
    if (_node_prefs->ui_auto_off_delay > 0) {
#ifdef KEEP_DISPLAY_ON_USB
      // Opt-in: refresh the auto-off deadline while externally powered, so the
      // timer counts from the moment external power is removed. Off by default
      // because OLED panels burn in quickly; only enable for LCD targets or
      // where the display is replaceable.
      if (board.isExternalPowered()) {
        _auto_off = millis() + _node_prefs->ui_auto_off_delay * 1000;
      }
#endif
      if (millis() > _auto_off) {
        if (sleep_screen != NULL && curr != msg_preview) {
          curr = sleep_screen;
          _display->startFrame();
          sleep_screen->render(*_display);
          _display->endFrame();
        }
        if (_node_prefs->ui_auto_off_blank &&
              !(_node_prefs->ui_auto_off_keep_msgs 
                          && curr == msg_preview)) { 
            // don't blank if messages are waiting
            _display->turnOff(true);
        } else {
          _display->turnOff();
        }
      }
    }
  }

#ifdef PIN_VIBRATION
  vibration.loop();
#endif

#ifdef AUTO_SHUTDOWN_MILLIVOLTS
  if (millis() > next_batt_chck) {
    uint16_t milliVolts = getBattMilliVolts();
    if (milliVolts > 0 && milliVolts < AUTO_SHUTDOWN_MILLIVOLTS) {
      if(!board.isExternalPowered()) {
        if (_display != NULL) {
          _display->startFrame();
          _display->setTextSize(2);
          _display->setColor(UIColor::warning_txt);
          _display->drawTextCentered(_display->width() / 2, 20, "Low Battery.");
          _display->drawTextCentered(_display->width() / 2, 40, "Shutting Down!");
          _display->endFrame();
          if (_display->isEink() == false) { delay(3000); }
        }
        shutdown();
      }
    }
    next_batt_chck = millis() + 8000;
  }
#endif
}

char UITask::checkDisplayOn(char c) {
  if (_display != NULL) {
    if (!_display->isOn()) {
      _display->turnOn(_node_prefs->ui_max_partial);   // turn display on and consume event
      // the panel slept on the rest face: wake back onto the home page
      if (curr == sleep_screen) curr = home;
      c = 0;
    }
    _auto_off = millis() + _node_prefs->ui_auto_off_delay * 1000;   // extend auto-off timer
    if (_node_prefs->ui_backlight_on_keys) {
      _backlight_off = millis() + _node_prefs->ui_backlight_delay * 1000;
    }
    _next_refresh = 0;  // trigger refresh
  }
  return c;
}

char UITask::handleLongPress(char c) {
  if (millis() - ui_started_at < 8000) {   // long press in first 8 seconds since startup -> CLI/rescue
    the_mesh->enterCLIRescue();
    c = 0;   // consume event
  }
  return c;
}

char UITask::handleDoubleClick(char c) {
  MESH_DEBUG_PRINTLN("UITask: double-click triggered");
  checkDisplayOn(c);
  return c;
}

char UITask::handleTripleClick(char c) {
  MESH_DEBUG_PRINTLN("UITask: triple click triggered");
  checkDisplayOn(c);
  toggleBuzzer();
  c = 0;
  return c;
}

#if UI_HAS_JOYSTICK
// buttons locked: ignore the joystick, except a press just after Menu double-click (unlock)
int UITask::handleLocked(int ev, char key) {
  if (ev == BUTTON_EVENT_NONE) return ev;
  if (ev == BUTTON_EVENT_LONG_PRESS && millis() - ui_started_at < 8000) return ev;  // keep CLI/rescue

  if (_display != NULL && _display->isOn()) {   // if screen is off, leave it off
    if (key == KEY_ENTER && ev == BUTTON_EVENT_CLICK && millis() < _unlock_until) {
      lockButtons(false);
    } else {
      checkDisplayOn(0);
      showAlert("Locked: Menu x2", 1200);
    }
  }
  return BUTTON_EVENT_NONE;
}

void UITask::lockButtons(bool lock) {
  _locked = lock;
  _unlock_until = 0;
  checkDisplayOn(0);
  showAlert(lock ? "Keys locked" : "Unlocked", 800);
}
#endif

bool UITask::getGPSState() {
  if (_sensors != NULL) {
    int num = _sensors->getNumSettings();
    for (int i = 0; i < num; i++) {
      if (strcmp(_sensors->getSettingName(i), "gps") == 0) {
        return !strcmp(_sensors->getSettingValue(i), "1");
      }
    }
  }
  return false;
}

void UITask::toggleGPS() {
    if (_sensors != NULL) {
    // toggle GPS on/off
    int num = _sensors->getNumSettings();
    for (int i = 0; i < num; i++) {
      if (strcmp(_sensors->getSettingName(i), "gps") == 0) {
        if (strcmp(_sensors->getSettingValue(i), "1") == 0) {
          _node_prefs->getGpsPrefs()->setGpsEnabled(*_sensors, false);
          notify(UIEventType::ack);
        } else {
          _node_prefs->getGpsPrefs()->setGpsEnabled(*_sensors, true);
          notify(UIEventType::ack);
        }
        the_mesh->savePrefs();
        showAlert(_node_prefs->getGpsPrefs()->isGpsEnabled() ? "GPS: Enabled" : "GPS: Disabled", 800);
        _next_refresh = 0;
        break;
      }
    }
  }
}

void UITask::triggerGPS() {
  LocationProvider* location = _sensors != NULL ? _sensors->getLocationProvider() : NULL;
  if (location != NULL && !(location->hasHardwareEnableState() && !location->isHardwareEnabled())
      && location->startOnce()) {
    notify(UIEventType::ack);
  }
  _next_refresh = 0;
}

void UITask::toggleBuzzer() {
    // Toggle buzzer quiet mode
  #ifdef PIN_BUZZER
    if (buzzer.isQuiet()) {
      buzzer.quiet(false);
      notify(UIEventType::ack);
    } else {
      buzzer.quiet(true);
    }
    _node_prefs->buzzer_quiet = buzzer.isQuiet();
    the_mesh->savePrefs();
    showAlert(buzzer.isQuiet() ? "Buzzer: OFF" : "Buzzer: ON", 800);
    _next_refresh = 0;  // trigger refresh
  #endif
}
