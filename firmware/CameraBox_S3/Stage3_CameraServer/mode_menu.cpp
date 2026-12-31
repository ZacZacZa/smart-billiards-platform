/*
 * mode_menu.cpp — boot-time mode selection (shown before anything else starts)
 *
 * The Camera Box has two identities, picked with the side button (D7, to GND):
 *   1. BILLIARD   → Stage 3 capture server (WiFi AP + web app + capture FSM)
 *   2. COMPANION  → Escape Game box (escape.cpp: enroll/judge/ring/audio)
 *
 * Button semantics on the menu:
 *   short press  (< 0.5 s)  → switch between the two modes
 *   long press   (≥ 0.7 s)  → validate the highlighted mode (chime + green flash)
 *   no press for 45 s       → auto-boot the highlighted mode (bench safety:
 *                             a bare board with no button wired never hangs)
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

static const uint16_t LONGPRESS_MS     = 700;
static const uint8_t  DEBOUNCE_MS      = 25;
static const uint32_t MENU_TIMEOUT_MS  = 45000;  // no press at all → auto-boot

static const char* const MODE_LABELS[3] = { "BILLIARD", "COMPANION", "AI BOX" };
static const char* const MODE_SUB[3]    = { "pool table recorder", "escape game box", "object recognition" };

static bool btnDown() { return digitalRead(PIN_BTN) == LOW; }

// ring color preview for the highlighted mode
static void previewRing(AppMode sel) {
  if (sel == APP_BILLIARDS)      strip.fill(strip.Color(0, SAFE_LED_BRI, 0));
  else if (sel == APP_COMPANION) strip.fill(strip.Color(0, SAFE_LED_BRI / 2, SAFE_LED_BRI));
  else                           strip.fill(strip.Color(SAFE_LED_BRI / 2, 0, SAFE_LED_BRI));  // purple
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

  // three rows at 15 px pitch: boxes 19-33, 34-48, 49-63 (no room for a hint
  // line; the serial log and the manual carry the short/long press guidance)
  for (uint8_t i = 0; i < 3; i++) {
    uint8_t boxY  = 19 + i * 15;
    uint8_t textY = boxY + 11;
    char line[24];
    snprintf(line, sizeof(line), "%u  %s", i + 1, MODE_LABELS[i]);
    u8g2.setFont(u8g2_font_6x12_tf);
    if ((AppMode)i == sel) {
      u8g2.setDrawColor(1);
      u8g2.drawBox(0, boxY, 128, 14);
      u8g2.setDrawColor(0);
      u8g2.drawStr(4, textY, line);
      u8g2.setDrawColor(1);
    } else {
      u8g2.drawStr(4, textY, line);
    }
  }

  u8g2.sendBuffer();
  xSemaphoreGive(wireMux);
}

// ── BUTTON EVENTS ─────────────────────────────────────────────────────────────
enum PressEvt : uint8_t { PRESS_SHORT, PRESS_LONG, PRESS_TIMEOUT };
static PressEvt waitForPress(uint32_t sinceMs) {
  while (!btnDown()) {
    if (millis() - sinceMs >= MENU_TIMEOUT_MS) return PRESS_TIMEOUT;
    delay(10);
  }
  delay(DEBOUNCE_MS);
  uint32_t t0 = millis();
  while (btnDown()) {
    if (millis() - t0 >= LONGPRESS_MS) return PRESS_LONG;   // fires while held
    delay(10);
  }
  delay(DEBOUNCE_MS);                    // released quickly → short press
  return PRESS_SHORT;
}

static void waitRelease() {
  while (btnDown()) delay(10);
  delay(DEBOUNCE_MS);
}

// ── PUBLIC API (called from setup()) ─────────────────────────────────────────
AppMode runModeMenu() {
  AppMode sel = APP_BILLIARDS;
  drawMenu(sel);
  uint32_t menuStart = millis();
  for (;;) {
    PressEvt ev = waitForPress(menuStart);
    if (ev == PRESS_LONG) {
      waitRelease();
      // validate feedback: green flash + confirmation chime
      strip.fill(strip.Color(0, SAFE_LED_BRI, 0));
      strip.show();
      if (ampOk) { playToneHz(880.0f, 60); delay(30); playToneHz(1318.5f, 110); }
      Serial.printf("[MENU] validated: %s\n", MODE_LABELS[sel]);
      return sel;
    }
    if (ev == PRESS_TIMEOUT) {
      // No press within 45 s (e.g. bare board on the bench, no button wired
      // yet, or nobody watching): boot the highlighted mode anyway so the
      // box never hangs at the menu.
      Serial.printf("[MENU] timeout, no button press → auto-boot %s\n",
                    MODE_LABELS[sel]);
      return sel;
    }
    sel = (AppMode)((sel + 1) % 3);      // BILLIARD → COMPANION → AI BOX → ...
    if (ampOk) playToneHz(660.0f, 40);   // tick
    drawMenu(sel);
    menuStart = millis();                // user is present: restart the window
  }
}

// (the old runCompanionIdle() stub was removed when the real escape firmware
// landed — companion mode now boots into escape.cpp via setup())
