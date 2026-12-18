/*
 * Stage 1A + 1C  Hardware Diagnostic  —  Wireless Remote (Seeed Studio XIAO ESP32-C6)
 *
 * Tests: I2C Scan (0x3C SH1106 OLED + 0x24 PN532 RFID), 4×3 Matrix Keypad (7 pins),
 *        Momentary Button (D1), Coin Vibrator on 2N2222A (D0), and Bi-Directional ESP-NOW.
 *
 * ── ARDUINO IDE SETTINGS ────────────────────────────────────────────────────────
 *  Board Package : esp32 by Espressif Systems v3.0.4 or newer
 *  Board         : XIAO_ESP32C6
 *  USB CDC On Boot: Enabled  (keeps Serial on USB-C; frees D6/D7 for keypad rows R3/R4)
 *
 * ── REQUIRED LIBRARIES (Arduino Library Manager) ────────────────────────────────
 *  • U8g2        by olikraus          (search: "U8g2")
 *  • Keypad      by Mark Stanley      (search: "Keypad")
 *  • Adafruit PN532                   (search: "Adafruit PN532")
 *
 * ── HARDWARE PRE-CHECK ───────────────────────────────────────────────────────────
 *  PN532 DIP switches MUST be set to I2C mode before power:
 *    SEL0 = ON (position 1), SEL1 = OFF (position 2)
 * ─────────────────────────────────────────────────────────────────────────────────
 */

#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <U8g2lib.h>
#include <Keypad.h>
#include <Adafruit_PN532.h>

// ── PIN DEFINITIONS (11/11 XIAO ESP32-C6 GPIOs) ──────────────────────────────
const uint8_t PIN_VIBRATOR = D0;  // → 1 kΩ → 2N2222A Base
const uint8_t PIN_BTN      = D1;  // → Momentary button → GND (INPUT_PULLUP)
const uint8_t PIN_I2C_SDA  = D4;  // Shared I2C Data  (OLED 0x3C + PN532 0x24)
const uint8_t PIN_I2C_SCL  = D5;  // Shared I2C Clock (100 kHz for PN532 stability)

// 4×3 Matrix Membrane Keypad (Rows = Dupont connector pins 1–4, Cols = pins 5–7)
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

// ── DISPLAY & RFID INSTANCES ──────────────────────────────────────────────────
// U8G2_R0 = normal orientation. Change to U8G2_R1/R2/R3 to rotate 90/180/270°.
U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE);
// -1 for IRQ and RESET: Adafruit_PN532 polls pure 4-wire I2C
Adafruit_PN532 nfc(-1, -1, &Wire);

// ── SHARED ESP-NOW PACKET (must match Camera Box sketch exactly) ──────────────
enum MsgType : uint8_t {
  MSG_STATE_HEARTBEAT = 1,
  MSG_TRIGGER_CAPTURE = 2,
  MSG_ACK             = 3
};

// hwFlags bitmask
const uint8_t FLAG_OLED_OK   = 0x01;
const uint8_t FLAG_RFID_OK   = 0x02;
const uint8_t FLAG_MPU_OK    = 0x04;
const uint8_t FLAG_TOF_OK    = 0x08;
const uint8_t FLAG_SD_OK     = 0x10;
const uint8_t FLAG_CAM_OK    = 0x20;
const uint8_t FLAG_AUDIO_OK  = 0x40;

typedef struct __attribute__((packed)) {
  uint8_t  senderRole;    // 1 = Remote (C6), 2 = Camera Box (S3)
  uint8_t  msgType;       // MsgType
  uint32_t seqId;
  char     lastKey;
  bool     btnPressed;
  uint8_t  rfidUid[7];
  uint8_t  rfidLen;
  uint16_t tofDistMm;
  int16_t  pitchDeg10;    // Pitch × 10
  int16_t  rollDeg10;     // Roll × 10
  uint8_t  hwFlags;
  uint16_t shotCount;
} DiagPacket;

const uint8_t BROADCAST_MAC[6]  = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
const uint8_t ESPNOW_CHANNEL    = 1;

DiagPacket txPkt = {};
volatile DiagPacket rxCamPkt    = {};
volatile bool gotCamPacket      = false;
volatile bool gotAckPulse       = false;
volatile uint32_t lastRxMs      = 0;
uint32_t lastTxSentMs           = 0;
uint32_t lastRttMs              = 0;

// ── LOCAL DIAGNOSTIC STATE ────────────────────────────────────────────────────
bool oledFound  = false;
bool pn532Found = false;
char lastKeyChar = '-';
char uidHexStr[22] = "NONE";

bool hapticActive   = false;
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
    if (tmp.senderRole == 2) {   // From Camera Box
      memcpy((void*)&rxCamPkt, &tmp, sizeof(DiagPacket));
      lastRxMs    = millis();
      gotCamPacket = true;
      if (tmp.msgType == MSG_ACK) {
        lastRttMs  = millis() - lastTxSentMs;
        gotAckPulse = true;
      }
    }
  }
}

void sendPacket(uint8_t type) {
  txPkt.senderRole = 1;
  txPkt.msgType    = type;
  txPkt.seqId++;
  txPkt.lastKey    = lastKeyChar;
  txPkt.btnPressed = (stableBtnState == LOW);
  txPkt.hwFlags    = (oledFound ? FLAG_OLED_OK : 0) | (pn532Found ? FLAG_RFID_OK : 0);
  lastTxSentMs     = millis();
  esp_now_send(BROADCAST_MAC, (const uint8_t*)&txPkt, sizeof(txPkt));
}

// ── XIAO C6 ANTENNA CONFIG ────────────────────────────────────────────────────
// Selects onboard ceramic antenna (GPIO3 = RF switch enable, GPIO14 = antenna select)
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
  digitalWrite(WIFI_ANT_CONFIG, LOW);  // LOW = onboard ceramic, HIGH = U.FL external
#else
  pinMode(14, OUTPUT);
  digitalWrite(14, LOW);
#endif
}

// ── I2C SCAN ──────────────────────────────────────────────────────────────────
void scanI2CBus() {
  Serial.println("\n--- Scanning Remote I2C Bus (D4=SDA, D5=SCL) ---");
  for (uint8_t addr = 0x08; addr < 0x78; addr++) {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() == 0) {
      Serial.printf("  [OK] Found I2C device at 0x%02X", addr);
      if (addr == 0x3C) { Serial.print(" (SH1106 1.3\" OLED)");  oledFound  = true; }
      if (addr == 0x24) { Serial.print(" (PN532 NFC/RFID)");     pn532Found = true; }
      Serial.println();
    }
  }
  if (!oledFound)  Serial.println("  [WARN] OLED 0x3C not detected!");
  if (!pn532Found) Serial.println("  [WARN] PN532 0x24 not detected — check DIP: SEL0=ON, SEL1=OFF");
}

// ── ESP-NOW INIT ──────────────────────────────────────────────────────────────
void initEspNow() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  esp_wifi_set_promiscuous(true);
  esp_wifi_set_channel(ESPNOW_CHANNEL, WIFI_SECOND_CHAN_NONE);
  esp_wifi_set_promiscuous(false);

  Serial.print("Remote C6 Wi-Fi STA MAC: ");
  Serial.println(WiFi.macAddress());

  if (esp_now_init() != ESP_OK) {
    Serial.println("[ERR] ESP-NOW init failed!");
    return;
  }
  esp_now_register_send_cb(onDataSent);
  esp_now_register_recv_cb(onDataRecv);

  esp_now_peer_info_t peerInfo = {};
  memcpy(peerInfo.peer_addr, BROADCAST_MAC, 6);
  peerInfo.channel = ESPNOW_CHANNEL;
  peerInfo.encrypt = false;
  esp_now_add_peer(&peerInfo);
}

// ── OLED HUD ──────────────────────────────────────────────────────────────────
void drawRemoteHud() {
  if (!oledFound) return;
  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_6x10_tf);

  // Top status bar
  bool camOnline = gotCamPacket && ((millis() - lastRxMs) < 3500);
  uint32_t upSec = millis() / 1000;
  char line[32];
  snprintf(line, sizeof(line), "REM %02lu:%02lu | %s",
           (unsigned long)(upSec / 60), (unsigned long)(upSec % 60),
           camOnline ? "CAM OK" : "NO CAM");
  u8g2.drawStr(0, 9, line);
  u8g2.drawHLine(0, 11, 128);

  // Keypad & side button
  snprintf(line, sizeof(line), "KEY:[%c]  BTN(D1):%s",
           lastKeyChar, (stableBtnState == LOW) ? "DOWN" : "UP  ");
  u8g2.drawStr(0, 23, line);

  // RFID status & last UID
  snprintf(line, sizeof(line), "RFID:%s", pn532Found ? uidHexStr : "ERR 0x24");
  u8g2.drawStr(0, 35, line);

  // Camera Box live telemetry via ESP-NOW
  if (camOnline) {
    snprintf(line, sizeof(line), "ToF:%4umm RTT:%lums",
             rxCamPkt.tofDistMm, (unsigned long)lastRttMs);
    u8g2.drawStr(0, 48, line);

    snprintf(line, sizeof(line), "P:%+d.%d/R:%+d.%d Sh:%u",
             rxCamPkt.pitchDeg10 / 10, abs(rxCamPkt.pitchDeg10 % 10),
             rxCamPkt.rollDeg10  / 10, abs(rxCamPkt.rollDeg10  % 10),
             rxCamPkt.shotCount);
    u8g2.drawStr(0, 60, line);
  } else {
    u8g2.drawStr(0, 49, "Waiting for S3 Cam...");
    u8g2.drawStr(0, 61, "D1=Snapshot  *=Mode");
  }

  u8g2.sendBuffer();
}

// ── SETUP ─────────────────────────────────────────────────────────────────────
void setup() {
  Serial.begin(115200);
  delay(800);
  Serial.println("\n=== STAGE 1A: XIAO ESP32-C6 REMOTE DIAGNOSTIC ===");

  pinMode(PIN_VIBRATOR, OUTPUT);
  digitalWrite(PIN_VIBRATOR, LOW);
  pinMode(PIN_BTN, INPUT_PULLUP);

  configureC6Antenna();

  // Boot double-buzz confirms 2N2222A + coin motor are wired correctly
  digitalWrite(PIN_VIBRATOR, HIGH); delay(70);
  digitalWrite(PIN_VIBRATOR, LOW);  delay(70);
  digitalWrite(PIN_VIBRATOR, HIGH); delay(70);
  digitalWrite(PIN_VIBRATOR, LOW);

  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  Wire.setClock(100000);  // 100 kHz — PN532 is unreliable at 400 kHz
  scanI2CBus();

  if (oledFound) {
    u8g2.begin();
  }

  if (pn532Found) {
    nfc.begin();
    uint32_t versiondata = nfc.getFirmwareVersion();
    if (versiondata) {
      Serial.printf("  [OK] PN532 Firmware v%u.%u\n",
                    (unsigned)((versiondata >> 16) & 0xFF),
                    (unsigned)((versiondata >>  8) & 0xFF));
      nfc.SAMConfig();
      nfc.setPassiveActivationRetries(0x02);  // Non-blocking short retries
    } else {
      Serial.println("  [ERR] PN532 did not respond to getFirmwareVersion()");
      pn532Found = false;
    }
  }

  initEspNow();
  drawRemoteHud();
}

// ── LOOP ──────────────────────────────────────────────────────────────────────
void loop() {
  updateHaptic();

  // Buzz when Camera Box ACKs — confirms ESP-NOW link and round-trip
  if (gotAckPulse) {
    gotAckPulse = false;
    triggerHaptic(35);
  }

  // 1. Scan 4×3 Matrix Keypad
  char key = keypad.getKey();
  if (key) {
    lastKeyChar = key;
    Serial.printf("[KEYPAD] Pressed: %c\n", key);
    triggerHaptic(65);
    sendPacket(MSG_STATE_HEARTBEAT);
  }

  // 2. Debounce Momentary Metal Push-Button (D1)
  bool reading = digitalRead(PIN_BTN);
  if (reading != lastBtnReading) {
    lastDebounceMs = millis();
  }
  if ((millis() - lastDebounceMs) > 25) {
    if (reading != stableBtnState) {
      stableBtnState = reading;
      if (stableBtnState == LOW) {
        Serial.println("[BTN D1] Pressed → Requesting Camera Snapshot + Audio Test!");
        triggerHaptic(130);
        sendPacket(MSG_TRIGGER_CAPTURE);
      } else {
        sendPacket(MSG_STATE_HEARTBEAT);
      }
    }
  }
  lastBtnReading = reading;

  // 3. Poll PN532 RFID every 250 ms — short timeout keeps keypad responsive
  static uint32_t lastRfidPollMs = 0;
  if (pn532Found && (millis() - lastRfidPollMs >= 250)) {
    lastRfidPollMs = millis();
    uint8_t uid[7] = {0};
    uint8_t uidLen  = 0;
    if (nfc.readPassiveTargetID(PN532_MIFARE_ISO14443A, uid, &uidLen, 35)) {
      txPkt.rfidLen = (uidLen > 7) ? 7 : uidLen;
      memcpy(txPkt.rfidUid, uid, txPkt.rfidLen);

      char *p = uidHexStr;
      for (uint8_t i = 0; i < txPkt.rfidLen; i++) {
        p += sprintf(p, "%02X%s", uid[i], (i + 1 < txPkt.rfidLen) ? ":" : "");
      }
      Serial.printf("[RFID] Tag UID (%u bytes): %s\n", uidLen, uidHexStr);
      triggerHaptic(150);
      sendPacket(MSG_STATE_HEARTBEAT);
    }
  }

  // 4. Periodic 1 Hz ESP-NOW heartbeat
  static uint32_t lastHeartbeatMs = 0;
  if (millis() - lastHeartbeatMs >= 1000) {
    lastHeartbeatMs = millis();
    sendPacket(MSG_STATE_HEARTBEAT);
  }

  // 5. 10 Hz OLED refresh
  static uint32_t lastOledMs = 0;
  if (millis() - lastOledMs >= 100) {
    lastOledMs = millis();
    drawRemoteHud();
  }
}
