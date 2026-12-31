/*
 * mode_menu.cpp — boot-time mode selection (shown before anything else starts)
 *
 * The Camera Box has two identities, picked with the side button (D7, to GND):
 *   1. BILLIARD   → Stage 3 capture server (WiFi AP + web app + capture FSM)
 *   2. COMPANION  → Escape Game companion box (stub — firmware is a later stage)
 *
 * Button semantics on the menu:
 *   short press  (< 0.5 s)  → switch between the two modes
 *   long press   (≥ 0.7 s)  → validate the highlighted mode (chime + green flash)
 *
 * The LED ring previews the highlighted mode (green = billiard, blue =
 * companion) so the menu is usable even if the OLED is not attached.
 *
 * During normal billiards operation, holding the button ~3 s reboots the box
 * back into this menu (see loop() in the .ino).
 */
#include <Arduino.h>
#include <U8g2lib.h>
#include <Adafruit_NeoPixel.h>
#include "shared.h"

extern U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2;   // defined in .ino
extern Adafruit_NeoPixel strip;                   // defined in .ino

static const uint16_t LONGPRESS_MS = 700;
static const uint8_t  DEBOUNCE_MS  = 25;

static const char* const MODE_LABELS[2] = { "BILLIARD", "COMPANION" };
static const char* const MODE_SUB[2]    = { "pool table recorder", "escape game box" };

static bool btnDown() { return digitalRead(PIN_BTN) == LOW; }

// ring color preview for the highlighted mode
static void previewRing(AppMode sel) {
  if (sel == APP_BILLIARDS) strip.fill(strip.Color(0, SAFE_LED_BRI, 0));
  else                      strip.fill(strip.Color(0, SAFE_LED_BRI / 2, SAFE_LED_BRI));
  strip.show();
}

// ── MENU SCREEN ───────────────────────────────────────────────────────────────
static void drawMenu(AppMode sel) {
  previewRing(sel);
  Serial.printf("[MENU] %s (%s) — short press: switch, long press: validate\n",
                MODE_LABELS[sel], MODE_SUB[sel]);
  if (!oledOk) return;
  if (xSemaphoreTake(wireMux, pdMS_TO_TICKS(50)) != pdTRUE) return;

  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_7x14B_tr);
  u8g2.drawStr(22, 13, "MODE SELECT");
  u8g2.drawHLine(0, 17, 128);

  for (uint8_t i = 0; i < 2; i++) {
    uint8_t boxY  = 20 + i * 19;   // row boxes: 20-36, 39-55
    uint8_t textY = boxY + 13;
    char line[24];
    snprintf(line, sizeof(line), "%u  %s", i + 1, MODE_LABELS[i]);
    u8g2.setFont(u8g2_font_7x14_tr);
    if ((AppMode)i == sel) {
      u8g2.setDrawColor(1);
      u8g2.drawBox(0, boxY, 128, 17);
      u8g2.setDrawColor(0);
      u8g2.drawStr(4, textY, line);
      u8g2.setFont(u8g2_font_5x8_tf);
      u8g2.drawStr(112, textY - 4, "OK?");
      u8g2.setDrawColor(1);
    } else {
      u8g2.drawStr(4, textY, line);
    }
  }

  u8g2.setFont(u8g2_font_5x8_tf);
  u8g2.drawStr(19, 63, "short=next  long=OK");
  u8g2.sendBuffer();
  xSemaphoreGive(wireMux);
}

// ── BUTTON: returns true on long press (validate), false on short (switch) ───
static bool waitForPress() {
  while (!btnDown()) delay(10);          // wait for press
  delay(DEBOUNCE_MS);
  uint32_t t0 = millis();
  while (btnDown()) {
    if (millis() - t0 >= LONGPRESS_MS) return true;   // fires while still held
    delay(10);
  }
  delay(DEBOUNCE_MS);                    // released quickly → short press
  return false;
}

static void waitRelease() {
  while (btnDown()) delay(10);
  delay(DEBOUNCE_MS);
}

// ── PUBLIC API (called from setup()) ─────────────────────────────────────────
AppMode runModeMenu() {
  AppMode sel = APP_BILLIARDS;
  drawMenu(sel);
  for (;;) {
    if (waitForPress()) {
      waitRelease();
      // validate feedback: green flash + confirmation chime
      strip.fill(strip.Color(0, SAFE_LED_BRI, 0));
      strip.show();
      if (ampOk) { playToneHz(880.0f, 60); delay(30); playToneHz(1318.5f, 110); }
      Serial.printf("[MENU] validated: %s\n", MODE_LABELS[sel]);
      return sel;
    }
    sel = (sel == APP_BILLIARDS) ? APP_COMPANION : APP_BILLIARDS;
    if (ampOk) playToneHz(660.0f, 40);   // tick
    drawMenu(sel);
  }
}

// ── COMPANION STUB (Escape Game firmware = later stage) ──────────────────────
static void drawCompanionScreen() {
  if (!oledOk) return;
  if (xSemaphoreTake(wireMux, pdMS_TO_TICKS(50)) != pdTRUE) return;
  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_7x14B_tr);
  u8g2.drawStr(13, 13, "COMPANION MODE");
  u8g2.drawHLine(0, 17, 128);
  u8g2.setFont(u8g2_font_6x10_tf);
  u8g2.drawStr(0, 32, "Escape Game box");
  u8g2.drawStr(0, 44, "firmware: next stage");
  u8g2.setFont(u8g2_font_5x8_tf);
  u8g2.drawStr(0, 63, "long press = mode menu");
  u8g2.sendBuffer();
  xSemaphoreGive(wireMux);
}

void runCompanionIdle() {
  Serial.println("[MODE] Companion (Escape Game) selected — stub until that stage");
  strip.fill(strip.Color(0, SAFE_LED_BRI / 2, SAFE_LED_BRI));
  strip.show();
  for (;;) {
    drawCompanionScreen();
    if (btnDown()) {
      uint32_t t0 = millis();
      while (btnDown()) {
        if (millis() - t0 >= LONGPRESS_MS) {
          if (ampOk) playToneHz(880.0f, 90);
          Serial.println("[MODE] long press → reboot to mode menu");
          delay(300);
          ESP.restart();      // clean path back to the boot menu
        }
        delay(10);
      }
    }
    delay(100);
  }
}
