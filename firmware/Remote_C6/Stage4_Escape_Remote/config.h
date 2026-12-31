/*
 * config.h — Stage 4 Escape Remote (Seeed Studio XIAO ESP32-C6)
 * All pins, addresses, and timing constants in one place.
 *
 * Board settings (Arduino IDE):
 *   Board: XIAO_ESP32C6 | USB CDC On Boot: Enabled (frees D6/D7 for keypad)
 *
 * Libraries: U8g2, Keypad (Mark Stanley), Adafruit PN532, ArduinoJson (v7)
 */
#pragma once
#include <Arduino.h>

// ── PINS (11/11 GPIOs; same map as Stage 1A) ─────────────────────────────────
#define PIN_VIBRATOR  D0   // → 1 kΩ → 2N2222A base (coin motor)
#define PIN_BTN       D1   // momentary button → GND (INPUT_PULLUP)
#define PIN_I2C_SDA   D4   // OLED 0x3C + PN532 0x24
#define PIN_I2C_SCL   D5
// keypad rows D2, D3, D6, D7 — cols D8, D9, D10 (see .ino keymap)

// ── I2C ───────────────────────────────────────────────────────────────────────
#define I2C_ADDR_OLED  0x3C
#define I2C_ADDR_PN532 0x24
#define I2C_CLOCK_HZ   100000   // PN532 is unreliable at 400 kHz

// ── ESP-NOW ───────────────────────────────────────────────────────────────────
#define ESPNOW_CHANNEL 1

// ── RFID ──────────────────────────────────────────────────────────────────────
#define RFID_POLL_MS        40    // non-blocking poll interval
#define RFID_READ_TIMEOUT   35    // readPassiveTargetID timeout (ms)
#define RFID_WINDOW_MS      1000  // hit-rate sliding window
#define RFID_LOCKIN_MS      900   // steady-hold time that validates a badge
#define MAX_BADGES          20

// ── MORSE ─────────────────────────────────────────────────────────────────────
#define MORSE_DOT_MAX_MS    300
#define MORSE_CHAR_GAP_MS   900

// ── INPUT ─────────────────────────────────────────────────────────────────────
#define BTN_DEBOUNCE_MS     25
#define PIN_MAX_LEN         8

// ── MODES ─────────────────────────────────────────────────────────────────────
#define MODE_KEY_ESCAPE   '1'   // * then 1
#define ADMIN_CODE_SETUP  "*#99"  // keypad sequence for setup portal
#define PORTAL_SSID       "EscapeRemote-Setup"
#define PORTAL_PASS       "escape123"

// ── STORAGE (LittleFS) ────────────────────────────────────────────────────────
#define PATH_BADGES    "/badges.json"
#define PATH_SCENARIO  "/scenario.json"
#define PATH_SETTINGS  "/settings.json"
