/*
 * Stage 4 — Escape Remote (Seeed Studio XIAO ESP32-C6)
 *
 * The game engine half of the AI Escape Room:
 *   - Mode select on the keypad: * then 1 = escape game, *#99 = setup portal
 *     (or hold D1 at boot for the portal)
 *   - Escape game: walks the scenario deck (LittleFS scenario.json):
 *     camera riddles (judged by the Camera Box over ESP-NOW), RFID badge hunts
 *     with hit-rate proximity haptics, badge sequences, digicodes, Morse in/out,
 *     safe cracker, precision hold
 *   - Setup portal: SoftAP "EscapeRemote-Setup" @192.168.4.1 — badge registry,
 *     scenario editor, object enrollment on the box, settings (setup_portal)
 *   - Default (billiards) mode is a light passthrough HUD until the Stage 3
 *     Remote scoreboard sketch exists
 *
 * Board settings (Arduino IDE):
 *   Board: XIAO_ESP32C6 | USB CDC On Boot: Enabled (frees D6/D7 for keypad)
 * Libraries: U8g2, Keypad, Adafruit PN532, ArduinoJson (v7)
 *
 * Files:
 *   config.h         pins + timing constants
 *   storage_mgr      badges/scenario/settings in LittleFS (ArduinoJson)
 *   rfid_scanner     PN532 poll + hit-rate + lock-in (pure logic: scan_logic.h)
 *   haptics_core.h   pure pattern scheduler (motor glue applies the PWM)
 *   input_mgr        keypad + D1 debounce + Morse feed (pure logic: morse.h/.cpp)
 *   oled_ui          SH1106 screens
 *   espnow_link      ESP-NOW EscapePackets + box heartbeats
 *   game_engine      scenario FSM
 *   setup_portal     SoftAP config page
 *   test/            host-runnable logic tests (no Arduino needed)
 */

#include <Arduino.h>
#include <Wire.h>
#include "config.h"
#include "storage_mgr.h"
#include "rfid_scanner.h"
#include "input_mgr.h"
#include "oled_ui.h"
#include "espnow_link.h"
#include "game_engine.h"
#include "setup_portal.h"

static void bootBuzz() {
  analogWrite(PIN_VIBRATOR, 200); delay(70);
  analogWrite(PIN_VIBRATOR, 0);   delay(70);
  analogWrite(PIN_VIBRATOR, 200); delay(70);
  analogWrite(PIN_VIBRATOR, 0);
}

static void scanI2C() {
  for (uint8_t addr = 0x08; addr < 0x78; addr++) {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() == 0) {
      if (addr == I2C_ADDR_OLED)  g_oledOk = true;
      if (addr == I2C_ADDR_PN532) g_pn532Ok = true;
    }
  }
  if (!g_oledOk)  Serial.println("[WARN] OLED 0x3C not found");
  if (!g_pn532Ok) Serial.println("[WARN] PN532 0x24 not found");
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\n=== STAGE 4: ESCAPE REMOTE (XIAO ESP32-C6) ===");

  pinMode(PIN_VIBRATOR, OUTPUT);
  analogWrite(PIN_VIBRATOR, 0);
  pinMode(PIN_BTN, INPUT_PULLUP);

  bootBuzz();

  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  Wire.setClock(I2C_CLOCK_HZ);
  scanI2C();

  oledInit();
  inputInit();
  rfidInit();

  if (!storageBegin()) Serial.println("[ERR] storage unavailable, running on defaults");
  loadSettings();
  loadBadges();

  espnowInit();

  // hold D1 at boot → straight into the setup portal
  bool setupAtBoot = digitalRead(PIN_BTN) == LOW;
  engineBegin(setupAtBoot ? ENG_SETUP : ENG_BILLIARDS);
  Serial.printf("[OK] engine: %s, %u stages, %u badges\n",
                setupAtBoot ? "SETUP" : "BILLIARDS", engineStageCount(), g_badgeCount);
}

void loop() {
  inputTick();
  inputMorseTick();
  rfidTick();

  if (engineMode() == ENG_SETUP) {
    static bool portalUp = false;
    if (!portalUp) {
      portalUp = true;
      portalBegin();
    }
    portalTick();
    return;
  }

  engineTick();
}
