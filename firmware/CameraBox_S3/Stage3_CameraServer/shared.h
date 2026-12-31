/*
 * shared.h — Stage 3 Camera Server (XIAO ESP32-S3 Sense)
 * Constants, tunables, and shared state used across all sketch files.
 *
 * Board settings (Arduino IDE):
 *   Board: XIAO_ESP32S3 | PSRAM: OPI PSRAM | Flash: 8MB | USB CDC On Boot: Enabled
 */
#pragma once
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include "escape_protocol.h"

// ── EXTERNAL PINS (XIAO ESP32-S3 Sense) — same map as Stage 1B ───────────────
#define PIN_I2S_BCLK  D0   // MAX98357A bit clock
#define PIN_I2S_LRC   D1   // MAX98357A word select
#define PIN_I2S_DOUT  D2   // MAX98357A data in
#define PIN_NEOPIXEL  D3   // WS2812B 12-LED ring (direct, no resistor)
#define PIN_I2C_SDA   D4   // I2C: OLED 0x3C, MPU6050 0x68, VL53L1X 0x29
#define PIN_I2C_SCL   D5
#define PIN_BTN       D7   // momentary button → GND (INPUT_PULLUP)
// D8/D9/D10 reserved for internal MicroSD SPI — never wire
#define PIN_SD_CS     21

// ── LED RING ──────────────────────────────────────────────────────────────────
constexpr uint16_t NUM_LEDS     = 12;   // WS2812B ring
constexpr uint8_t  SAFE_LED_BRI = 55;   // keep brightness easy on the eyes + battery

// ── WIFI SOFTAP ───────────────────────────────────────────────────────────────
#define AP_SSID      "SmartBilliards-CAM"
#define AP_PASSWORD  "billiards123"
#define AP_CHANNEL   1
#define HTTP_PORT_API     80   // API + static web app
#define HTTP_PORT_STREAM  81   // MJPEG stream (long-lived, own httpd instance)

// ── CAPTURE GEOMETRY ──────────────────────────────────────────────────────────
#define GRAY_W 160
#define GRAY_H 120
#define GRAY_LEN (GRAY_W * GRAY_H)   // QQVGA grayscale, 1 byte/px
#define DIFF_DELTA 18                // per-pixel change threshold

// ── TUNABLE SETTINGS (editable via POST /settings) ────────────────────────────
struct Settings {
  uint16_t tofMarginMm   = 150;    // ToF this far below table dist = obstructed
  uint16_t motionThresh  = 60;     // changed pixels on 160x120 = motion
  uint16_t settleFrames  = 10;     // consecutive still+clear frames = settled (5 fps → 2 s)
  float    obstructFrac  = 0.35f;  // changed-pixel fraction = person, not balls
  uint8_t  placeThresh   = 13;     // mean absdiff (0-255) below which Place locks
};

// ── FSM ───────────────────────────────────────────────────────────────────────
enum FsmState : uint8_t { FSM_IDLE, FSM_OBSTRUCTED, FSM_MOVING, FSM_SETTLING, FSM_SETTLED };
inline const char* fsmName(FsmState s) {
  switch (s) {
    case FSM_OBSTRUCTED: return "OBSTRUCTED";
    case FSM_MOVING:     return "MOVING";
    case FSM_SETTLING:   return "SETTLING";
    case FSM_SETTLED:    return "SETTLED";
    default:             return "IDLE";
  }
}

// ── CAMERA MODES (single sensor, switched at runtime) ────────────────────────
enum CamMode : uint8_t { CAM_GRAY, CAM_STREAM, CAM_HIRES };

// ── APP MODES (chosen on the boot menu with the side button) ─────────────────
enum AppMode : uint8_t { APP_BILLIARDS, APP_COMPANION, APP_AIBOX };
inline const char* appName(AppMode m) {
  switch (m) {
    case APP_COMPANION: return "companion";
    case APP_AIBOX:     return "aibox";
    default:            return "billiards";
  }
}

// ── SHARED STATE (guard with stateMux) ────────────────────────────────────────
struct SharedState {
  FsmState fsm = FSM_IDLE;
  bool     gameActive = false;
  char     gameId[24] = "";
  uint16_t p1 = 0, p2 = 0;
  uint32_t gameStartMs = 0;
  uint16_t statesCaptured = 0;
  char     latestStateUrl[96] = "";

  uint16_t tableDistMm = 0;     // learned at game start / recalibrate
  uint16_t liveDistMm  = 0;
  float    tiltDeg     = 0.0f;  // deviation from pointing straight down
  bool     flatOk      = false;
  bool     mountOk     = false;
  bool     tofClearOk  = true;

  bool     placeActive = false;
  bool     placeLocked = false;
  float    placeDiff   = 1.0f;
  char     placeTargetUrl[96] = "";

  CamMode  camMode  = CAM_GRAY;
  uint8_t  batteryPct = 100;    // runtime estimate (no free ADC pin; see manual)

  // ── escape mode (APP_COMPANION) ──
  uint8_t  escVerify   = ESC_VSTATUS_NONE;  // EscVerifyStatus
  char     escLabel[ESC_TEXT_LEN] = "";     // identified label (also on a miss)
  uint8_t  escConf     = 0;                 // 0-255
  uint8_t  escJudge    = ESC_JUDGE_COLOR;
  char     escTarget[ESC_TEXT_LEN] = "";
  uint8_t  escRingPattern = ESC_RING_OFF;   // EscRingPattern
  uint8_t  escRingR = 0, escRingG = 0, escRingB = 0;
  uint8_t  escObjectCount = 0;

  // ── AI recognition box mode (APP_AIBOX) ──
  uint8_t  aiObjectCount = 0;
  char     aiLabel[24] = "";      // last matched object name ("" = none yet)
  char     aiColor[12] = "";      // dominant color name of last object seen
  uint8_t  aiConf      = 0;       // 0-255
  bool     aiFound     = false;   // last recognition matched an enrolled object
  bool     aiBusy      = false;   // a recognition trigger is pending
};

// ── CROSS-FILE GLOBALS (defined in the .ino) ─────────────────────────────────
extern Settings   g_settings;
extern SharedState g_state;
extern SemaphoreHandle_t stateMux;   // shared state
extern SemaphoreHandle_t camMux;     // camera mode switching + fb access
extern SemaphoreHandle_t sdMux;      // SD card (SPI) access
extern SemaphoreHandle_t wireMux;    // I2C bus (OLED/MPU/ToF)

extern bool oledOk, mpuOk, tofOk, sdOk, camOk, ampOk;

// event flags consumed by loop() for chimes / LED flashes
extern volatile bool     evCaptureFlash;    // a state was just captured
extern volatile bool     evPlaceJustLocked; // place mode just locked in
extern volatile bool     evGameStarted;
extern volatile bool     evGameEnded;

// app mode chosen on the boot menu (valid once g_modeSelected is true)
extern volatile AppMode g_appMode;
extern volatile bool    g_modeSelected;

// ── CROSS-FILE FUNCTIONS ──────────────────────────────────────────────────────
// mode_menu.cpp
AppMode  runModeMenu();       // blocks until the side button validates a mode
// escape.cpp (APP_COMPANION mode)
void     escapeInit();                     // load object DB + baseline (setup, companion)
void     escapeTick();                     // loop: verify FSM + ring render + heartbeat
void     escapeOnPacket(const EscapePacket* pkt);   // ESP-NOW input (from espnow_relay)
bool     escapeVerifyArm(uint8_t riddleId, uint8_t judge, const char* target, uint32_t timeoutMs);
bool     escapeEnrollSync(const char* name, uint32_t timeoutMs, char* outJson, size_t outLen);
int      escapeObjectsJson(char* out, size_t outLen);
bool     escapeDeleteObject(int id);
bool     escapeRecaptureBaseline();
void     escapeSetRing(uint8_t pattern, uint8_t r, uint8_t g, uint8_t b);
// ai_recognition.cpp (APP_AIBOX mode)
void     aiInit();                          // load object DB + baseline (setup, aibox)
void     aiTick();                          // loop: triggers + recognition + ring/heartbeat
bool     aiRecognizeArm();                  // start one recognition (button/API), false if busy
bool     aiEnrollSync(const char* name, char* outJson, size_t outLen);
int      aiObjectsJson(char* out, size_t outLen);
bool     aiDeleteObject(int id);
bool     aiRecaptureBaseline();
// camera_fsm.cpp
void     startFsmTask();
bool     captureSettledState();
void     learnTableDistance();
// calibration.cpp
void     loadCalibration();
uint16_t calibBallRadiusPx();
int      calibBallColors(uint8_t* hs, uint8_t* ss, uint8_t* vs, int maxOut);
bool     calibHomography(float* H9);
const uint8_t* calibTableRgb();                 // /config/table.rgb565, cached
bool     calibSetCorners(const float* px8, char* out, size_t outLen);
// balltrack.cpp
struct BallDetection {
  uint8_t  x, y;          // centroid, 160x120 px
  uint8_t  r;             // radius px
  char     color[10];     // "yellow" etc, "unknown" when unsure
  uint8_t  count;         // estimated balls in this blob (merged > 1)
  float    xmm, ymm;      // table mm (valid only when homography calibrated)
};
int      balltrackExtract(const uint8_t* rgb565, const uint8_t* baseRgb565,
                          BallDetection* out, int maxOut);
// http_api.cpp
void     startHttpServers();
// espnow_relay.cpp
void     initEspNow();
void     espNowTick();
// main .ino helpers
void     playToneHz(float freqHz, uint16_t durationMs, int16_t amplitude);
void     chimeCaptured();
void     chimePlaceLocked();
void     chimeGameStart();
void     chimeGameEnd();
uint16_t readTofMm();
float    readTiltDeg();
void     pushEvent(const char* type, const char* detail);
int      drainEventsJson(char* out, size_t outLen);
