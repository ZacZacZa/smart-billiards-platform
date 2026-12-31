/*
 * Stage 3 — Camera Box Server (Seeed Studio XIAO ESP32-S3 Sense)
 *
 * Turns the Camera Box into an autonomous pool-table state recorder:
 *   - Boot mode menu on the side button (short press = switch BILLIARD /
 *     COMPANION, long press = validate; hold 3 s later = back to the menu)
 *   - COMPANION = Escape Game box: object enrollment + camera judging
 *     (escape.cpp/recognize.cpp), ESP-NOW EscapePackets, /escape/* API
 *   - Hosts WiFi SoftAP "SmartBilliards-CAM" (192.168.4.1)
 *   - Serves the companion web app from SD /www on port 80 + MJPEG on port 81
 *   - Runs the capture FSM on Core 1: VL53L1X obstruction + MPU6050 mount check
 *     + 160x120 grayscale frame-diff settling → UXGA JPEG to /shots/<game>/,
 *     JSONL log to /logs/, chime + green LED flash on capture
 *   - Place mode: diffs live gray frame against saved .gray thumbnail of a
 *     target state → chime + green ring when the layout matches
 *   - ESP-NOW relay to the Remote (score/timer push, key events)
 *
 * HTTP API (mirrors vision/mock_camera_box.py exactly):
 *   GET  /  /…  → static web app from /www ; /shots/* → captured JPEGs
 *   GET  /stream (port 81)        → MJPEG multipart VGA
 *   GET  /telemetry               → JSON status
 *   GET  /state/latest            → latest settled JPEG
 *   GET  /history[?game=<id>]     → games list / states of one game
 *   GET  /events                  → drain pending events (remote keys, locks)
 *   POST /game/start | /game/end
 *   POST /command                 → {score:{p1,p2}} | {chime} | {led_color_rgb:[r,g,b]}
 *   POST /settings                → {tof_margin_mm, motion_thresh, settle_frames}
 *   POST /place/target {state} | /place/clear
 *   POST /mount/recalibrate
 *
 * Libraries (same as Stage 1B): U8g2, Adafruit MPU6050, VL53L1X (Pololu),
 * Adafruit NeoPixel. Board: XIAO_ESP32S3, OPI PSRAM, 8MB flash, USB CDC on.
 */

#include <Arduino.h>
#include <Wire.h>
#include <SPI.h>
#include <FS.h>
#include <SD.h>
#include <WiFi.h>
#include <esp_camera.h>
#include <ESP_I2S.h>
#include <U8g2lib.h>
#include <Adafruit_MPU6050.h>
#include <Adafruit_Sensor.h>
#include <VL53L1X.h>
#include <Adafruit_NeoPixel.h>
#include <math.h>

#include "shared.h"

// ── CAMERA PIN MAP (Sense B2B — do not change) ───────────────────────────────
#define PWDN_GPIO_NUM   -1
#define RESET_GPIO_NUM  -1
#define XCLK_GPIO_NUM   10
#define SIOD_GPIO_NUM   40
#define SIOC_GPIO_NUM   39
#define Y9_GPIO_NUM     48
#define Y8_GPIO_NUM     11
#define Y7_GPIO_NUM     12
#define Y6_GPIO_NUM     14
#define Y5_GPIO_NUM     16
#define Y4_GPIO_NUM     18
#define Y3_GPIO_NUM     17
#define Y2_GPIO_NUM     15
#define VSYNC_GPIO_NUM  38
#define HREF_GPIO_NUM   47
#define PCLK_GPIO_NUM   13

// ── GLOBALS ───────────────────────────────────────────────────────────────────
Settings    g_settings;
SharedState g_state;
SemaphoreHandle_t stateMux, camMux, sdMux, wireMux;

bool oledOk = false, mpuOk = false, tofOk = false;
bool sdOk = false, camOk = false, ampOk = false;

volatile bool evCaptureFlash = false, evPlaceJustLocked = false;
volatile bool evGameStarted = false, evGameEnded = false;

const uint32_t AUDIO_SR_HZ  = 16000;

volatile AppMode g_appMode      = APP_BILLIARDS;  // set by the boot menu
volatile bool    g_modeSelected = false;          // true once a mode is validated

U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE);
Adafruit_MPU6050  mpu;
VL53L1X           tofSensor;
Adafruit_NeoPixel strip(NUM_LEDS, PIN_NEOPIXEL, NEO_GRB + NEO_KHZ800);
I2SClass          i2sAmp;

static uint32_t bootMs;
static char     statusLine[32] = "boot";

// ── EVENT QUEUE (for GET /events) ─────────────────────────────────────────────
static char   evQueue[8][160];
static uint8_t evHead = 0, evTail = 0;

void pushEvent(const char* type, const char* detail) {
  uint8_t next = (evHead + 1) % 8;
  if (next == evTail) return;  // full, drop
  snprintf(evQueue[evHead], sizeof(evQueue[0]),
           "{\"type\":\"%s\",\"detail\":\"%s\",\"ms\":%lu}",
           type, detail ? detail : "", (unsigned long)millis());
  evHead = next;
}

int drainEventsJson(char* out, size_t outLen) {
  size_t used = 0;
  used += snprintf(out, outLen, "{\"events\":[");
  bool first = true;
  while (evTail != evHead && used < outLen - 170) {
    used += snprintf(out + used, outLen - used, "%s%s", first ? "" : ",", evQueue[evTail]);
    evTail = (evTail + 1) % 8;
    first = false;
  }
  used += snprintf(out + used, outLen - used, "]}");
  return used;
}

// ── AUDIO ─────────────────────────────────────────────────────────────────────
void playToneHz(float freqHz, uint16_t durationMs, int16_t amplitude = 7000) {
  if (!ampOk) return;
  const size_t CHUNK = 128;
  int16_t buf[CHUNK];
  uint32_t total = (AUDIO_SR_HZ * durationMs) / 1000, gen = 0;
  while (gen < total) {
    size_t n = min((uint32_t)CHUNK, total - gen);
    for (size_t i = 0; i < n; i++) {
      buf[i] = (int16_t)(sinf(2.0f * PI * freqHz * (float)(gen + i) / (float)AUDIO_SR_HZ) * amplitude);
    }
    i2sAmp.write((uint8_t*)buf, n * sizeof(int16_t));
    gen += n;
  }
}

void chimeCaptured()    { playToneHz(1046.5f, 70); delay(40); playToneHz(1568.0f, 110); }
void chimePlaceLocked() { playToneHz(784.0f, 80); delay(30); playToneHz(1046.5f, 80); delay(30); playToneHz(1568.0f, 160); }
void chimeGameStart()   { playToneHz(880.0f, 90); delay(30); playToneHz(1174.7f, 120); }
void chimeGameEnd()     { playToneHz(1174.7f, 90); delay(30); playToneHz(880.0f, 140); }

// ── SENSORS (call with wireMux held) ──────────────────────────────────────────
uint16_t readTofMm() {
  if (!tofOk) return 0;
  uint16_t d = tofSensor.read();
  if (tofSensor.timeoutOccurred()) return 0;
  return d;
}

float readTiltDeg() {
  if (!mpuOk) return 999.0f;
  sensors_event_t a, g, t;
  mpu.getEvent(&a, &g, &t);
  // Face 1 (camera) pointing straight down → az ≈ -9.81 → tilt 0°
  float cosT = -a.acceleration.z / 9.81f;
  cosT = constrain(cosT, -1.0f, 1.0f);
  return acosf(cosT) * 57.2958f;
}

// ── HARDWARE INIT ─────────────────────────────────────────────────────────────
bool initCamera() {
  camera_config_t config = {};
  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer   = LEDC_TIMER_0;
  config.pin_d0 = Y2_GPIO_NUM;  config.pin_d1 = Y3_GPIO_NUM;
  config.pin_d2 = Y4_GPIO_NUM;  config.pin_d3 = Y5_GPIO_NUM;
  config.pin_d4 = Y6_GPIO_NUM;  config.pin_d5 = Y7_GPIO_NUM;
  config.pin_d6 = Y8_GPIO_NUM;  config.pin_d7 = Y9_GPIO_NUM;
  config.pin_xclk  = XCLK_GPIO_NUM;
  config.pin_pclk  = PCLK_GPIO_NUM;
  config.pin_vsync = VSYNC_GPIO_NUM;
  config.pin_href  = HREF_GPIO_NUM;
  config.pin_sccb_sda = SIOD_GPIO_NUM;
  config.pin_sccb_scl = SIOC_GPIO_NUM;
  config.pin_pwdn  = PWDN_GPIO_NUM;
  config.pin_reset = RESET_GPIO_NUM;
  config.xclk_freq_hz = 20000000;
  // Start at max resolution in PSRAM; FSM switches down to grayscale QQVGA.
  config.pixel_format = PIXFORMAT_JPEG;
  config.frame_size   = FRAMESIZE_UXGA;
  config.jpeg_quality = 10;
  config.fb_count     = 2;
  config.fb_location  = CAMERA_FB_IN_PSRAM;
  config.grab_mode    = CAMERA_GRAB_LATEST;

  if (esp_camera_init(&config) != ESP_OK) {
    Serial.println("[ERR] camera init failed — re-seat OV5640 ribbon");
    return false;
  }
  return true;
}

void scanI2CBus() {
  for (uint8_t addr = 0x08; addr < 0x78; addr++) {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() == 0) {
      if (addr == 0x3C) oledOk = true;
      if (addr == 0x68) mpuOk  = true;
      if (addr == 0x29) tofOk  = true;
    }
  }
}

// ── OLED HUD (loop, 2 Hz) ─────────────────────────────────────────────────────
void drawHud() {
  if (!oledOk) return;
  SharedState s;
  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(10)) == pdTRUE) { s = g_state; xSemaphoreGive(stateMux); }
  else return;

  if (xSemaphoreTake(wireMux, pdMS_TO_TICKS(30)) != pdTRUE) return;
  u8g2.clearBuffer();

  // top bar: link/mode, timer, battery
  u8g2.setFont(u8g2_font_6x10_tf);
  char top[40];
  if (s.gameActive) {
    uint32_t el = (millis() - s.gameStartMs) / 1000;
    snprintf(top, sizeof(top), "REC %02lu:%02lu  BAT %u%%",
             (unsigned long)(el / 60), (unsigned long)(el % 60), s.batteryPct);
  } else {
    snprintf(top, sizeof(top), "SB-CAM  BAT %u%%", s.batteryPct);
  }
  u8g2.drawStr(0, 8, top);
  u8g2.drawHLine(0, 11, 128);

  // center: score or SSID
  if (s.gameActive) {
    u8g2.setFont(u8g2_font_10x20_tf);
    char score[24];
    snprintf(score, sizeof(score), "P1 %u : %u P2", s.p1, s.p2);
    u8g2.drawStr(8, 34, score);
    u8g2.setFont(u8g2_font_6x10_tf);
    char mid[32];
    snprintf(mid, sizeof(mid), "states: %u", s.statesCaptured);
    u8g2.drawStr(0, 46, mid);
  } else {
    u8g2.setFont(u8g2_font_6x10_tf);
    u8g2.drawStr(0, 26, "WiFi: " AP_SSID);
    u8g2.drawStr(0, 36, "open http://192.168.4.1");
  }

  // bottom: status
  u8g2.drawHLine(0, 51, 128);
  u8g2.drawStr(0, 62, statusLine);
  u8g2.sendBuffer();
  xSemaphoreGive(wireMux);
}

// ── LED RING (loop) ───────────────────────────────────────────────────────────
void updateLeds() {
  SharedState s;
  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(10)) == pdTRUE) { s = g_state; xSemaphoreGive(stateMux); }
  else return;

  uint32_t now = millis();
  if (!s.mountOk && s.gameActive) {
    // slow red pulse — mount problem
    uint8_t v = (now / 400) % 2 ? SAFE_LED_BRI : 0;
    strip.fill(strip.Color(v, 0, 0));
  } else if (s.placeActive) {
    if (s.placeLocked) strip.fill(strip.Color(0, SAFE_LED_BRI, 0));
    else               strip.fill(strip.Color(SAFE_LED_BRI, SAFE_LED_BRI / 3, 0));  // amber
  } else if (s.fsm == FSM_SETTLING) {
    strip.fill(strip.Color(SAFE_LED_BRI, SAFE_LED_BRI, SAFE_LED_BRI));  // table illumination
  } else if (evCaptureFlash) {
    strip.fill(strip.Color(0, SAFE_LED_BRI, 0));
  } else {
    strip.clear();
  }
  strip.show();
}

// ── SETUP / LOOP ──────────────────────────────────────────────────────────────
void setup() {
  Serial.begin(115200);
  delay(300);
  bootMs = millis();
  Serial.println("\n=== Smart Billiards Stage 3 — Camera Box Server ===");

  stateMux = xSemaphoreCreateMutex();
  camMux   = xSemaphoreCreateMutex();
  sdMux    = xSemaphoreCreateMutex();
  wireMux  = xSemaphoreCreateMutex();

  pinMode(PIN_BTN, INPUT_PULLUP);
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  Wire.setClock(400000);
  scanI2CBus();

  if (oledOk) u8g2.begin();
  strip.begin();
  strip.setBrightness(255);
  strip.clear();
  strip.show();

  if (mpuOk) {
    if (!mpu.begin(0x68, &Wire)) { mpuOk = false; }
    else { mpu.setAccelerometerRange(MPU6050_RANGE_4_G); }
  }
  if (tofOk) {
    tofSensor.setBus(&Wire);
    tofSensor.setTimeout(200);
    if (!tofSensor.init()) { tofOk = false; }
    else {
      tofSensor.setDistanceMode(VL53L1X::Long);
      tofSensor.setMeasurementTimingBudget(50000);
      tofSensor.startContinuous(50);
    }
  }

  // amp on I2S (mic not needed for Stage 3 — see Stage 1B for PDM mic usage)
  i2sAmp.setPins(PIN_I2S_BCLK, PIN_I2S_LRC, PIN_I2S_DOUT);
  ampOk = i2sAmp.begin(I2S_MODE_STD, AUDIO_SR_HZ, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO);

  SPI.begin(D8, D9, D10, PIN_SD_CS);
  sdOk = SD.begin(PIN_SD_CS, SPI, 4000000);
  if (sdOk) { SD.mkdir("/shots"); SD.mkdir("/logs"); SD.mkdir("/www"); }

  camOk = initCamera();
  loadCalibration();  // re-apply saved table calibration (thresholds, exposure lock)

  // ── BOOT MODE MENU (blocks until the side button validates a mode) ─────────
  // short press = switch BILLIARD / COMPANION, long press = validate.
  AppMode mode = runModeMenu();
  g_appMode      = mode;
  g_modeSelected = true;
  Serial.printf("[OK] app mode: %s\n", appName(mode));

  if (mode == APP_COMPANION) {
    // Escape Game companion box: WiFi AP + /escape/* API + ESP-NOW escape
    // packets + recognition engine. No billiards capture FSM in this mode.
    WiFi.mode(WIFI_AP);
    WiFi.softAP(AP_SSID, AP_PASSWORD, AP_CHANNEL);
    Serial.printf("[OK] AP %s  ip=%s (companion)\n", AP_SSID, WiFi.softAPIP().toString().c_str());
    initEspNow();
    startHttpServers();
    escapeInit();
    if (ampOk) { playToneHz(659.3f, 80); delay(30); playToneHz(987.8f, 130); }
    strncpy(statusLine, "companion ready", sizeof(statusLine));
    return;
  }

  if (mode == APP_AIBOX) {
    // AI Object Recognition Box: WiFi AP + /ai/* API + offline recognition.
    // No billiards capture FSM, no escape ESP-NOW packets in this mode.
    WiFi.mode(WIFI_AP);
    WiFi.softAP(AP_SSID, AP_PASSWORD, AP_CHANNEL);
    Serial.printf("[OK] AP %s  ip=%s (aibox)\n", AP_SSID, WiFi.softAPIP().toString().c_str());
    initEspNow();
    startHttpServers();
    aiInit();
    if (ampOk) { playToneHz(587.3f, 80); delay(30); playToneHz(880.0f, 80); delay(30); playToneHz(1174.7f, 130); }
    strncpy(statusLine, "ai box ready", sizeof(statusLine));
    return;
  }

  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASSWORD, AP_CHANNEL);
  Serial.printf("[OK] AP %s  ip=%s\n", AP_SSID, WiFi.softAPIP().toString().c_str());

  initEspNow();
  startHttpServers();
  startFsmTask();

  if (ampOk) { playToneHz(880.0f, 90); delay(30); playToneHz(1318.5f, 120); }
  strncpy(statusLine, "ready", sizeof(statusLine));
  Serial.printf("[OK] peripherals: OLED:%d MPU:%d ToF:%d SD:%d CAM:%d AMP:%d\n",
                oledOk, mpuOk, tofOk, sdOk, camOk, ampOk);
}

// ── COMPANION MODE LOOP (escape game box) ─────────────────────────────────────
void drawCompanionHud() {
  if (!oledOk) return;
  SharedState s;
  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(10)) == pdTRUE) { s = g_state; xSemaphoreGive(stateMux); }
  else return;
  if (xSemaphoreTake(wireMux, pdMS_TO_TICKS(30)) != pdTRUE) return;
  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_7x14B_tr);
  u8g2.drawStr(13, 13, "COMPANION MODE");
  u8g2.drawHLine(0, 17, 128);
  u8g2.setFont(u8g2_font_6x10_tf);
  char line[40];
  snprintf(line, sizeof(line), "objects: %u  bat %u%%", s.escObjectCount, s.batteryPct);
  u8g2.drawStr(0, 31, line);
  const char* st = "idle";
  switch (s.escVerify) {
    case ESC_VSTATUS_PENDING:  st = "VERIFYING..."; break;
    case ESC_VSTATUS_MATCH:    st = "MATCH!"; break;
    case ESC_VSTATUS_NO_MATCH: st = "NO MATCH"; break;
    case ESC_VSTATUS_TIMEOUT:  st = "timeout"; break;
    case ESC_VSTATUS_BUSY:     st = "busy"; break;
    case ESC_VSTATUS_ERROR:    st = "error"; break;
    default: break;
  }
  snprintf(line, sizeof(line), "judge: %s", st);
  u8g2.drawStr(0, 44, line);
  if (s.escLabel[0]) {
    snprintf(line, sizeof(line), "saw: %s (%u%%)", s.escLabel, (s.escConf * 100) / 255);
    u8g2.drawStr(0, 57, line);
  } else {
    u8g2.drawStr(0, 57, "hold 3s = mode menu");
  }
  u8g2.sendBuffer();
  xSemaphoreGive(wireMux);
}

void companionLoop() {
  // battery estimate (same as billiards loop)
  uint32_t upMin = (millis() - bootMs) / 60000;
  uint8_t pct = upMin >= 570 ? 5 : 100 - (upMin * 95) / 570;
  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(5)) == pdTRUE) {
    g_state.batteryPct = pct;
    xSemaphoreGive(stateMux);
  }

  escapeTick();    // ring render, ESP-NOW queue, verify/enroll FSM, heartbeat

  static uint32_t lastHud = 0;
  if (millis() - lastHud > 500) {
    lastHud = millis();
    drawCompanionHud();
  }
  delay(40);       // fast tick so ring animations stay smooth
}

// ── AI BOX MODE LOOP (object recognition box) ─────────────────────────────────
void drawAiHud() {
  if (!oledOk) return;
  SharedState s;
  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(10)) == pdTRUE) { s = g_state; xSemaphoreGive(stateMux); }
  else return;
  if (xSemaphoreTake(wireMux, pdMS_TO_TICKS(30)) != pdTRUE) return;
  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_7x14B_tr);
  u8g2.drawStr(22, 13, "AI BOX MODE");
  u8g2.drawHLine(0, 17, 128);
  u8g2.setFont(u8g2_font_6x10_tf);
  char line[40];
  snprintf(line, sizeof(line), "taught objects: %u  bat %u%%", s.aiObjectCount, s.batteryPct);
  u8g2.drawStr(0, 31, line);
  if (s.aiBusy) {
    u8g2.drawStr(0, 44, "looking...");
  } else if (s.aiLabel[0]) {
    snprintf(line, sizeof(line), "saw: %s (%u%%)", s.aiLabel, (s.aiConf * 100) / 255);
    u8g2.drawStr(0, 44, line);
  } else if (s.aiColor[0]) {
    snprintf(line, sizeof(line), "unknown (%s)", s.aiColor);
    u8g2.drawStr(0, 44, line);
  } else {
    u8g2.drawStr(0, 44, "show me an object...");
  }
  u8g2.drawStr(0, 57, "btn = identify | 3s = menu");
  u8g2.sendBuffer();
  xSemaphoreGive(wireMux);
}

void aiLoop() {
  // battery estimate (same as the other loops)
  uint32_t upMin = (millis() - bootMs) / 60000;
  uint8_t pct = upMin >= 570 ? 5 : 100 - (upMin * 95) / 570;
  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(5)) == pdTRUE) {
    g_state.batteryPct = pct;
    xSemaphoreGive(stateMux);
  }

  aiTick();      // button + ToF triggers, recognition, ring, heartbeat

  static uint32_t lastHud = 0;
  if (millis() - lastHud > 500) {
    lastHud = millis();
    drawAiHud();
  }
  delay(40);
}

void loop() {
  // hold the side button ~3 s → reboot back to the boot mode menu
  static uint32_t btnHoldSince = 0;
  if (digitalRead(PIN_BTN) == LOW) {
    if (!btnHoldSince) btnHoldSince = millis();
    else if (millis() - btnHoldSince > 3000) {
      if (ampOk) playToneHz(880.0f, 90);
      Serial.println("[BTN] held 3 s → reboot to mode menu");
      delay(200);
      ESP.restart();
    }
  } else {
    btnHoldSince = 0;
  }

  if (g_appMode == APP_COMPANION) {
    companionLoop();
    return;
  }

  if (g_appMode == APP_AIBOX) {
    aiLoop();
    return;
  }

  // battery estimate: 100% → 5% over ~9.5 h of uptime (no free ADC pin; see manual)
  uint32_t upMin = (millis() - bootMs) / 60000;
  uint8_t pct = upMin >= 570 ? 5 : 100 - (upMin * 95) / 570;
  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(5)) == pdTRUE) {
    g_state.batteryPct = pct;
    xSemaphoreGive(stateMux);
  }

  // status line priority: mount warn > place > fsm
  SharedState s;
  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(5)) == pdTRUE) { s = g_state; xSemaphoreGive(stateMux); }
  if (s.gameActive && !s.mountOk)      strncpy(statusLine, "CHECK MOUNT!", sizeof(statusLine));
  else if (s.placeActive && s.placeLocked) strncpy(statusLine, "PLACE LOCKED!", sizeof(statusLine));
  else if (s.placeActive)              strncpy(statusLine, "placing balls...", sizeof(statusLine));
  else                                 strncpy(statusLine, fsmName(s.fsm), sizeof(statusLine));

  if (evCaptureFlash)   { evCaptureFlash = false;   chimeCaptured();    pushEvent("state_captured", g_state.latestStateUrl); }
  if (evPlaceJustLocked){ evPlaceJustLocked = false; chimePlaceLocked(); pushEvent("place_locked", g_state.placeTargetUrl); }
  if (evGameStarted)    { evGameStarted = false;    chimeGameStart(); }
  if (evGameEnded)      { evGameEnded = false;      chimeGameEnd(); }

  updateLeds();
  drawHud();
  espNowTick();
  delay(400);
}
