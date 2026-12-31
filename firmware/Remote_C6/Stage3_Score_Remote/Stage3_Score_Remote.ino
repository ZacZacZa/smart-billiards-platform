/*
 * Stage 3 — Score Remote (Seeed Studio XIAO ESP32-C6)
 *
 * The billiards scoreboard + score keypad for the Camera Box. Shows the live
 * game state pushed by the box over ESP-NOW (score, timer, states captured,
 * link status) and sends keypad score bumps back. The BOX applies the bumps
 * (firmware/CameraBox_S3/Stage3_CameraServer/score_logic.h), so scoring works
 * with no phone connected; the web app just reflects the same state.
 *
 * Key map:                        OLED layout:
 *   1 = P1 +1   4 = P1 -1         ┌──────────────────────────┐
 *   2 = P2 +1   5 = P2 -1         │ REM | CAM OK | T 12:34   │
 *   D = undo last bump            │ P1   3  :  5   P2        │
 *   * / # = free event keys       │ states: 7  1/2+ 4/5- D   │
 *   D1 button = event to the app  └──────────────────────────┘
 *
 * ── ARDUINO IDE SETTINGS ────────────────────────────────────────────────────────
 *  Board Package : esp32 by Espressif Systems v3.0.4 or newer
 *  Board         : XIAO_ESP32C6
 *  USB CDC On Boot: Enabled
 *
 * ── REQUIRED LIBRARIES (Arduino Library Manager) ────────────────────────────────
 *  • U8g2        by oikraus          (search: "U8g2")
 *  • Keypad      by Mark Stanley     (search: "Keypad")
 *  (No PN532 needed here — that's the Stage 4 escape Remote sketch.)
 *
 * NOTE: flash this together with the Stage 3 Camera Box firmware. The score
 * fields are appended to DiagPacket; this sketch needs the extended heartbeat.
 */

#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <U8g2lib.h>
#include <Keypad.h>

// ── PIN DEFINITIONS (same wiring as Stage 1A) ────────────────────────────────
const uint8_t PIN_VIBRATOR = D0;  // → 1 kΩ → 2N2222A Base
const uint8_t PIN_BTN      = D1;  // → Momentary button → GND (INPUT_PULLUP)
const uint8_t PIN_I2C_SDA  = D4;  // OLED 0x3C (PN532 shares the bus, unused here)
const uint8_t PIN_I2C_SCL  = D5;

// 4×3 Matrix Membrane Keypad (Rows = Dupont pins 1–4, Cols = pins 5–7)
const byte KEYPAD_ROWS = 4;
const byte KEYPAD_COLS = 3;
char keyMap[KEYPAD_ROWS][KEYPAD_COLS] = {
  {'1', '2', '3'},
  {'4', '5', '6'},
  {'7', '8', '9'},
  {'*', '0', '#'}
};
byte rowPins[KEYPAD_ROWS] = {D2, D3, D6, D7};
byte colPins[KEYPAD_COLS] = {D8, D9, D10};
Keypad keypad = Keypad(makeKeymap(keyMap), rowPins, colPins, KEYPAD_ROWS, KEYPAD_COLS);

U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE);

// ── SHARED ESP-NOW PACKET (must match the Camera Box sketch exactly) ─────────
enum MsgType : uint8_t {
  MSG_STATE_HEARTBEAT = 1,
  MSG_TRIGGER_CAPTURE = 2,
  MSG_ACK             = 3
};

const uint8_t FLAG_GAME_ACTIVE = 0x10;   // in box hwFlags
const uint8_t FLAG_MOUNT_OK    = 0x04;

typedef struct __attribute__((packed)) {
  uint8_t  senderRole;    // 1 = Remote (C6), 2 = Camera Box (S3)
  uint8_t  msgType;
  uint32_t seqId;
  char     lastKey;
  bool     btnPressed;
  uint8_t  rfidUid[7];
  uint8_t  rfidLen;
  uint16_t tofDistMm;
  int16_t  pitchDeg10;
  int16_t  rollDeg10;
  uint8_t  hwFlags;
  uint16_t shotCount;
  // Stage 3 additions (scoreboard heartbeat)
  uint16_t p1;
  uint16_t p2;
  uint16_t gameElapsedSec;
} DiagPacket;

const uint8_t BROADCAST_MAC[6]  = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
const uint8_t ESPNOW_CHANNEL    = 1;

DiagPacket txPkt = {};
volatile DiagPacket rxCamPkt    = {};
volatile bool gotCamPacket      = false;
volatile uint32_t lastRxMs      = 0;

// ── LOCAL STATE ───────────────────────────────────────────────────────────────
bool oledFound    = false;
char lastKeyChar  = '-';
uint16_t lastSeenP1 = 0, lastSeenP2 = 0;
bool scoreSeenOnce  = false;

bool hapticActive    = false;
uint32_t hapticOffMs = 0;

bool lastBtnReading   = HIGH;
bool stableBtnState   = HIGH;
uint32_t lastDebounceMs = 0;

// ── HAPTIC HELPERS ────────────────────────────────────────────────────────────
void triggerHaptic(uint16_t durationMs) {
  digitalWrite(PIN_VIBRATOR, HIGH);
  hapticActive = true;
  hapticOffMs  = millis() + durationMs;
}

void updateHaptic() {
  if (hapticActive && (int32_t)(millis() - hapticOffMs) >= 0) {
    digitalWrite(PIN_VIBRATOR, LOW);
    hapticActive = false;
  }
}

// ── ESP-NOW CALLBACKS (compatible with Arduino-ESP32 v3.0–v3.3+) ─────────────
#if defined(ESP_ARDUINO_VERSION) && (ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 3, 0))
void onDataSent(const wifi_tx_info_t *info, esp_now_send_status_t status) {
#else
void onDataSent(const uint8_t *mac_addr, esp_now_send_status_t status) {
#endif
  (void)status;
}

#if defined(ESP_ARDUINO_VERSION) && (ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 0, 0))
void onDataRecv(const esp_now_recv_info_t *info, const uint8_t *incomingData, int len) {
#else
void onDataRecv(const uint8_t *mac, const uint8_t *incomingData, int len) {
#endif
  if (len == sizeof(DiagPacket)) {
    DiagPacket tmp;
    memcpy(&tmp, incomingData, sizeof(DiagPacket));
    if (tmp.senderRole == 2) {   // from Camera Box
      memcpy((void*)&rxCamPkt, &tmp, sizeof(DiagPacket));
      lastRxMs     = millis();
      gotCamPacket = true;
    }
  }
}

void sendPacket(uint8_t type) {
  txPkt.senderRole = 1;
  txPkt.msgType    = type;
  txPkt.seqId++;
  txPkt.lastKey    = lastKeyChar;
  txPkt.btnPressed = (stableBtnState == LOW);
  txPkt.hwFlags    = oledFound ? 0x01 : 0;
  esp_now_send(BROADCAST_MAC, (const uint8_t*)&txPkt, sizeof(txPkt));
}

// ── XIAO C6 ANTENNA CONFIG ────────────────────────────────────────────────────
void configureC6Antenna() {
#ifdef WIFI_ENABLE
  pinMode(WIFI_ENABLE, OUTPUT);
  digitalWrite(WIFI_ENABLE, LOW);
#else
  pinMode(3, OUTPUT);
  digitalWrite(3, LOW);
#endif
#ifdef WIFI_ANT_CONFIG
  pinMode(WIFI_ANT_CONFIG, OUTPUT);
  digitalWrite(WIFI_ANT_CONFIG, LOW);
#else
  pinMode(14, OUTPUT);
  digitalWrite(14, LOW);
#endif
}

// ── OLED SCOREBOARD ───────────────────────────────────────────────────────────
void drawScoreHud() {
  if (!oledFound) return;
  bool camOnline = gotCamPacket && ((millis() - lastRxMs) < 3500);
  bool gameOn    = camOnline && (rxCamPkt.hwFlags & FLAG_GAME_ACTIVE);

  // game timer: heartbeat elapsed + local interpolation between heartbeats
  uint32_t el = rxCamPkt.gameElapsedSec;
  if (gameOn) el += (millis() - lastRxMs) / 1000;

  u8g2.clearBuffer();

  // top bar
  u8g2.setFont(u8g2_font_6x10_tf);
  char line[32];
  snprintf(line, sizeof(line), "REM | %s | T %02lu:%02lu",
           camOnline ? "CAM OK" : "NO CAM",
           (unsigned long)(el / 60), (unsigned long)(el % 60));
  u8g2.drawStr(0, 9, line);
  u8g2.drawHLine(0, 11, 128);

  if (!camOnline) {
    u8g2.drawStr(0, 30, "Waiting for Camera Box");
    u8g2.drawStr(0, 42, "power the box, pick");
    u8g2.drawStr(0, 54, "BILLIARD on its menu");
  } else if (!gameOn) {
    u8g2.drawStr(0, 30, "No game running");
    u8g2.drawStr(0, 42, "start one in the app");
    u8g2.drawStr(0, 54, "(or play: keys score)");
  } else {
    // big score
    u8g2.setFont(u8g2_font_10x20_tf);
    char score[20];
    snprintf(score, sizeof(score), "%u : %u", rxCamPkt.p1, rxCamPkt.p2);
    int w = u8g2.getStrWidth(score);
    u8g2.drawStr((128 - w) / 2, 38, score);
    u8g2.setFont(u8g2_font_6x10_tf);
    u8g2.drawStr(0, 38, "P1");
    u8g2.drawStr(112, 38, "P2");

    // bottom line: states + key hints
    u8g2.drawHLine(0, 44, 128);
    snprintf(line, sizeof(line), "states:%u 1/2+ 4/5- D", rxCamPkt.shotCount);
    u8g2.drawStr(0, 56, line);
    if (!(rxCamPkt.hwFlags & FLAG_MOUNT_OK)) {
      u8g2.drawStr(0, 64, "! CAM MOUNT");
    }
  }
  u8g2.sendBuffer();
}

// ── SETUP ─────────────────────────────────────────────────────────────────────
void setup() {
  Serial.begin(115200);
  delay(800);
  Serial.println("\n=== STAGE 3: SCORE REMOTE (XIAO ESP32-C6) ===");

  pinMode(PIN_VIBRATOR, OUTPUT);
  digitalWrite(PIN_VIBRATOR, LOW);
  pinMode(PIN_BTN, INPUT_PULLUP);

  configureC6Antenna();

  // boot double-buzz confirms 2N2222A + coin motor
  digitalWrite(PIN_VIBRATOR, HIGH); delay(70);
  digitalWrite(PIN_VIBRATOR, LOW);  delay(70);
  digitalWrite(PIN_VIBRATOR, HIGH); delay(70);
  digitalWrite(PIN_VIBRATOR, LOW);

  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  Wire.setClock(100000);
  Wire.beginTransmission(0x3C);
  oledFound = (Wire.endTransmission() == 0);
  if (!oledFound) Serial.println("[WARN] OLED 0x3C not detected");
  if (oledFound) u8g2.begin();

  // ESP-NOW on channel 1 (rides the Camera Box SoftAP channel)
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  esp_wifi_set_promiscuous(true);
  esp_wifi_set_channel(ESPNOW_CHANNEL, WIFI_SECOND_CHAN_NONE);
  esp_wifi_set_promiscuous(false);
  if (esp_now_init() != ESP_OK) {
    Serial.println("[ERR] ESP-NOW init failed");
    return;
  }
  esp_now_register_send_cb(onDataSent);
  esp_now_register_recv_cb(onDataRecv);
  esp_now_peer_info_t peerInfo = {};
  memcpy(peerInfo.peer_addr, BROADCAST_MAC, 6);
  peerInfo.channel = ESPNOW_CHANNEL;
  peerInfo.encrypt = false;
  esp_now_add_peer(&peerInfo);
  Serial.print("[OK] ESP-NOW ready, MAC ");
  Serial.println(WiFi.macAddress());

  drawScoreHud();
}

// ── LOOP ──────────────────────────────────────────────────────────────────────
void loop() {
  updateHaptic();

  // buzz when the score changes (confirms the box applied the bump)
  if (gotCamPacket && (rxCamPkt.hwFlags & FLAG_GAME_ACTIVE)) {
    if (scoreSeenOnce && (rxCamPkt.p1 != lastSeenP1 || rxCamPkt.p2 != lastSeenP2)) {
      triggerHaptic(40);
    }
    lastSeenP1 = rxCamPkt.p1;
    lastSeenP2 = rxCamPkt.p2;
    scoreSeenOnce = true;
  } else {
    scoreSeenOnce = false;
  }

  // keypad: any key goes to the box (score keys applied there, rest = events)
  char key = keypad.getKey();
  if (key) {
    lastKeyChar = key;
    Serial.printf("[KEYPAD] %c\n", key);
    triggerHaptic(50);
    sendPacket(MSG_STATE_HEARTBEAT);
  }

  // D1 side button → remote_button event in the app
  bool reading = digitalRead(PIN_BTN);
  if (reading != lastBtnReading) lastDebounceMs = millis();
  if ((millis() - lastDebounceMs) > 25 && reading != stableBtnState) {
    stableBtnState = reading;
    if (stableBtnState == LOW) {
      triggerHaptic(100);
      sendPacket(MSG_TRIGGER_CAPTURE);
    }
  }
  lastBtnReading = reading;

  // 4 Hz OLED refresh
  static uint32_t lastOledMs = 0;
  if (millis() - lastOledMs >= 250) {
    lastOledMs = millis();
    drawScoreHud();
  }
}
