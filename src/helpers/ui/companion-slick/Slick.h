#pragma once
// Slick portrait UI: shared geometry and drawing helpers for the 122x250 e-paper panel.
// Everything is drawn with DisplayDriver primitives only, so any 1-bit e-ink driver works.

#include <helpers/ui/DisplayDriver.h>
#include "digits.h"

namespace slick {

static constexpr int W = 122;
static constexpr int H = 250;
static constexpr int M = 6;          // side margin
static constexpr int CW = W - 2 * M;

static constexpr int TITLE_Y = 1;
static constexpr int BAND1_Y = 12;
static constexpr int BAND_END = 180;
static constexpr int STATUS_Y = 184;
static constexpr int STATUS_H = 62;

inline void ink(DisplayDriver& d)   { d.setColor(UIColor::primary_txt); }
inline void paper(DisplayDriver& d) { d.setColor(UIColor::window_bkg); }

inline int tw(DisplayDriver& d, const char* s, int size) {
  d.setTextSize(size);
  return d.getTextWidth(s);
}

inline void text(DisplayDriver& d, int x, int y, const char* s, int size = 1) {
  d.setTextSize(size);
  d.setCursor(x, y);
  d.print(s);
}

inline void textR(DisplayDriver& d, int x_right, int y, const char* s, int size = 1) {
  d.setTextSize(size);
  d.setCursor(x_right - d.getTextWidth(s) + 1, y);
  d.print(s);
}

inline void textC(DisplayDriver& d, int cx, int y, const char* s, int size = 1) {
  d.setTextSize(size);
  d.setCursor(cx - d.getTextWidth(s) / 2, y);
  d.print(s);
}

// one-pixel rule, inset from both sides: reads softer than a full-bleed line
inline void rule(DisplayDriver& d, int y) {
  d.fillRect(M, y, CW, 1);
}

// filled rounded rectangle, corner radius r
inline void rrect(DisplayDriver& d, int x, int y, int w, int h, int r) {
  if (r * 2 > (w < h ? w : h)) r = (w < h ? w : h) / 2;
  for (int j = 0; j < h; j++) {
    int dy = j < h - 1 - j ? j : h - 1 - j;
    int dx = 0;
    if (dy < r) {
      float f = (float)(r - dy) - 0.5f;
      dx = r - (int)(sqrtf((float)r * (float)r - f * f) + 0.5f);
    }
    if (dx < 0) dx = 0;
    d.fillRect(x + dx, y + j, w - 2 * dx, 1);
  }
}

// rounded outline
inline void rframe(DisplayDriver& d, int x, int y, int w, int h, int r) {
  ink(d);
  rrect(d, x, y, w, h, r);
  paper(d);
  rrect(d, x + 1, y + 1, w - 2, h - 2, r > 1 ? r - 1 : 0);
  ink(d);
}

// fully rounded ends
inline void capsule(DisplayDriver& d, int x, int y, int w, int h) {
  rrect(d, x, y, w, h, h / 2);
}

// black capsule with knocked-out text, centred
inline void badge(DisplayDriver& d, int y, const char* s, int h = 15) {
  int w = tw(d, s, 1) + 14;
  if (w > W - 2 * M) w = W - 2 * M;
  int x = (W - w) / 2;
  ink(d);
  capsule(d, x, y, w, h);
  paper(d);
  textC(d, W / 2, y + (h - 7) / 2, s);
  ink(d);
}

// page counter in a small pill, right aligned
inline void pagePill(DisplayDriver& d, const char* s) {
  int w = tw(d, s, 1) + 10;
  int x = W - M - w;
  rframe(d, x, 0, w, 11, 4);
  textC(d, x + w / 2, 2, s);
}

inline void head(DisplayDriver& d, const char* title, const char* pos) {
  ink(d);
  text(d, M, TITLE_Y, title);
  if (pos) pagePill(d, pos);
}

// ---- stroke-drawn numerals ----
inline int numWidth(const char* s) {
  int w = 0;
  for (const char* p = s; *p; p++) {
    if (*p >= '0' && *p <= '9') w += SLICK_DIGIT_W + 2;
    else if (*p == ':') w += 12;
    else if (*p == '-') w += 18;
    else w += 6;
  }
  return w > 2 ? w - 2 : 0;
}

inline void number(DisplayDriver& d, int x, int y, const char* s) {
  int cx = x;
  for (const char* p = s; *p; p++) {
    if (*p >= '0' && *p <= '9') {
      d.drawXbm(cx, y, slick_digits[*p - '0'], SLICK_DIGIT_W, SLICK_DIGIT_H);
      cx += SLICK_DIGIT_W + 2;
    } else if (*p == ':') {
      d.fillRect(cx + 2, y + 10, 4, 4);
      d.fillRect(cx + 2, y + 24, 4, 4);
      cx += 12;
    } else if (*p == '-') {
      d.fillRect(cx, y + 17, 16, 4);
      cx += 18;
    } else {
      cx += 6;
    }
  }
}

inline void numberC(DisplayDriver& d, int cx, int y, const char* s) {
  number(d, cx - numWidth(s) / 2, y, s);
}

// thick line, used for the mesh icon's edges
inline void thickLine(DisplayDriver& d, int x0, int y0, int x1, int y1, int t) {
  int dx = x1 - x0; if (dx < 0) dx = -dx;
  int dy = y1 - y0; if (dy < 0) dy = -dy;
  int n = dx > dy ? dx : dy;
  if (n == 0) { d.fillRect(x0 - t / 2, y0 - t / 2, t, t); return; }
  for (int i = 0; i <= n; i++) {
    int x = x0 + (x1 - x0) * i / n;
    int y = y0 + (y1 - y0) * i / n;
    d.fillRect(x - t / 2, y - t / 2, t, t);
  }
}

inline void disc(DisplayDriver& d, int cx, int cy, int r) {
  for (int j = -r; j <= r; j++)
    for (int i = -r; i <= r; i++)
      if (i * i + j * j <= r * r) d.fillRect(cx + i, cy + j, 1, 1);
}

// three linked nodes: the device's identity mark
inline void meshGlyph(DisplayDriver& d, int cx, int cy, int spread, int drop, int r = 6) {
  int ax = cx, ay = cy - drop;
  int bx = cx - spread, by = cy + drop / 2;
  int ex = cx + spread, ey = cy + drop / 2;
  thickLine(d, ax, ay, bx, by, 3);
  thickLine(d, ax, ay, ex, ey, 3);
  thickLine(d, bx, by, ex, ey, 3);
  disc(d, ax, ay, r);
  disc(d, bx, by, r);
  disc(d, ex, ey, r);
}

// node name: size 2 when it fits, size 1 otherwise
inline int nameBlock(DisplayDriver& d, int y, const char* name) {
  int len = strlen(name);
  if (len <= 10) { textC(d, W / 2, y, name, 2); return y + 16; }
  char tmp[22];
  int n = 0;
  while (name[n] && n < 19) { tmp[n] = name[n]; n++; }
  tmp[n] = 0;
  textC(d, W / 2, y + 4, tmp, 1);
  return y + 12;
}

// power symbol: a ring with a gap at the top and a rounded stem through it
inline void powerGlyph(DisplayDriver& d, int cx, int cy, int r) {
  int inner = r - 4;
  for (int y = -r; y <= r; y++) {
    for (int x = -r; x <= r; x++) {
      int d2 = x * x + y * y;
      if (d2 > r * r || d2 < inner * inner) continue;
      float ang = atan2f((float)x, (float)-y) * 57.29578f;   // 0 = straight up
      if (ang > -40.0f && ang < 40.0f) continue;             // gap
      d.fillRect(cx + x, cy + y, 1, 1);
    }
  }
  rrect(d, cx - 3, cy - r - 8, 6, r + 10, 3);
}

// secondary numerals, 13x24
inline int numWidthSm(const char* s) {
  int w = 0;
  for (const char* p = s; *p; p++) {
    if (*p >= '0' && *p <= '9') w += SLICK_DIGIT_SM_W + 2;
    else if (*p == ':') w += 8;
    else if (*p == '-') w += 13;
    else w += 4;
  }
  return w > 2 ? w - 2 : 0;
}

inline void numberSm(DisplayDriver& d, int x, int y, const char* s) {
  int cx = x;
  for (const char* p = s; *p; p++) {
    if (*p >= '0' && *p <= '9') {
      d.drawXbm(cx, y, slick_digits_sm[*p - '0'], SLICK_DIGIT_SM_W, SLICK_DIGIT_SM_H);
      cx += SLICK_DIGIT_SM_W + 2;
    } else if (*p == ':') {
      d.fillRect(cx + 1, y + 6, 3, 3);
      d.fillRect(cx + 1, y + 15, 3, 3);
      cx += 8;
    } else if (*p == '-') {
      d.fillRect(cx, y + 11, 11, 3);
      cx += 13;
    } else {
      cx += 4;
    }
  }
}

// copy at most max_chars characters of src into dst (null terminated)
inline void clip(char* dst, size_t size, const char* src, int max_chars) {
  int n = 0;
  while (src[n] && n < max_chars && (size_t)n < size - 1) { dst[n] = src[n]; n++; }
  dst[n] = 0;
}

} // namespace slick
