#include "oled_ui.h"
#include <U8g2lib.h>

bool g_oledOk = false;

// U8G2_R0 = normal orientation; change to R1/R2/R3 to rotate
static U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE);

#define FONT_LINE_H 10
#define FONT_W      6

void oledInit() {
  if (!g_oledOk) return;
  u8g2.begin();
  u8g2.setFont(u8g2_font_6x10_tf);
}

void oledBeginFrame() {
  if (!g_oledOk) return;
  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_6x10_tf);
}

void oledFlush() {
  if (!g_oledOk) return;
  u8g2.sendBuffer();
}

void oledStatusBar(const char* mode, int8_t found, int8_t total,
                   bool camOnline, uint32_t elapsedSec) {
  if (!g_oledOk) return;
  char line[28];
  if (found >= 0 && total > 0) {
    snprintf(line, sizeof(line), "%s %d/%d %s %02lu:%02lu", mode, found, total,
             camOnline ? "CAM" : "NOCAM",
             (unsigned long)(elapsedSec / 60), (unsigned long)(elapsedSec % 60));
  } else {
    snprintf(line, sizeof(line), "%s %s %02lu:%02lu", mode,
             camOnline ? "CAM" : "NOCAM",
             (unsigned long)(elapsedSec / 60), (unsigned long)(elapsedSec % 60));
  }
  u8g2.drawStr(0, 9, line);
  u8g2.drawHLine(0, 11, 128);
}

uint8_t oledWrappedText(const char* text, uint8_t startY, uint8_t maxLines) {
  if (!g_oledOk) return 0;
  const uint8_t charsPerLine = 128 / FONT_W;   // 21
  char buf[160];
  strlcpy(buf, text, sizeof(buf));
  uint8_t lines = 0;
  char* p = buf;
  while (*p && lines < maxLines) {
    size_t remain = strlen(p);
    size_t take = remain <= charsPerLine ? remain : charsPerLine;
    if (take < remain) {
      // walk back to the last space so words survive
      size_t cut = take;
      while (cut > 0 && p[cut] != ' ') cut--;
      if (cut > charsPerLine / 2) take = cut;
    }
    char saved = p[take];
    p[take] = 0;
    u8g2.drawStr(0, startY + lines * FONT_LINE_H, p);
    p[take] = saved;
    p += take;
    while (*p == ' ') p++;
    lines++;
  }
  return lines;
}

void oledProximityBar(uint8_t tier) {
  if (!g_oledOk) return;
  const uint8_t y = 55;
  const uint8_t segW = 128 / 3;
  for (uint8_t i = 0; i < 3; i++) {
    if (i < tier) u8g2.drawBox(i * segW + 1, y, segW - 2, 2);
    else          u8g2.drawFrame(i * segW + 1, y, segW - 2, 2);
  }
}

void oledInputEcho(uint8_t y, const char* label, const char* buf) {
  if (!g_oledOk) return;
  char line[28];
  snprintf(line, sizeof(line), "%s%s", label, buf);
  u8g2.drawStr(0, y, line);
}

void oledCenterLine(uint8_t y, const char* text) {
  if (!g_oledOk) return;
  uint8_t w = u8g2.getStrWidth(text);
  u8g2.drawStr(w < 128 ? (128 - w) / 2 : 0, y, text);
}

void oledSmallLine(uint8_t y, const char* text) {
  if (!g_oledOk) return;
  u8g2.setFont(u8g2_font_5x8_tf);
  u8g2.drawStr(0, y, text);
  u8g2.setFont(u8g2_font_6x10_tf);
}
