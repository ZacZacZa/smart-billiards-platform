/*
 * camera_fsm.cpp — autonomous capture state machine (runs as task on Core 1)
 *
 * Detection signals (per user spec):
 *   - VL53L1X ToF: body/arm over the felt shortens the distance reading
 *     → "obstructed" (also validates mount height, 300–2500 mm)
 *   - MPU6050: tilt angle from straight-down → mount flatness check
 *   - 160x120 grayscale frame differencing → ball motion / settling
 * On SETTLED during an active game: switches camera to UXGA JPEG, illuminates
 * the table with the white LED ring, saves /shots/<game>/state_XXXX.jpg plus a
 * raw .gray thumbnail (used by Place mode — no JPEG decoding needed on-chip).
 */
#include <Arduino.h>
#include <FS.h>
#include <SD.h>
#include <esp_camera.h>
#include <Adafruit_NeoPixel.h>
#include "shared.h"

extern Adafruit_NeoPixel strip;  // defined in .ino

static uint8_t* prevGray   = nullptr;
static uint8_t* targetGray = nullptr;
static bool     havePrev   = false;
static uint16_t stillCount = 0;
static uint32_t cooldownUntilMs = 0;

// ── CAMERA MODE SWITCHING (call with camMux held) ─────────────────────────────
static void camSwitch(pixformat_t fmt, framesize_t size) {
  sensor_t* s = esp_camera_sensor_get();
  if (!s) return;
  s->set_pixformat(s, fmt);
  s->set_framesize(s, size);
  // flush stale frames so AE/AWB settle
  for (int i = 0; i < 3; i++) {
    camera_fb_t* fb = esp_camera_fb_get();
    if (fb) esp_camera_fb_return(fb);
    vTaskDelay(pdMS_TO_TICKS(60));
  }
}

// exported for http_api.cpp (call with camMux held)
void camSetGrayMode()   { camSwitch(PIXFORMAT_GRAYSCALE, FRAMESIZE_QQVGA); havePrev = false; }
void camSetStreamMode() { camSwitch(PIXFORMAT_JPEG, FRAMESIZE_VGA); }

// ── SD HELPERS (call with sdMux held) ─────────────────────────────────────────
static bool sdWriteFile(const char* path, const uint8_t* data, size_t len) {
  File f = SD.open(path, FILE_WRITE);
  if (!f) return false;
  size_t w = f.write(data, len);
  f.close();
  return w == len;
}

static void sdAppendLine(const char* path, const char* line) {
  File f = SD.open(path, FILE_APPEND);
  if (!f) return;
  f.println(line);
  f.close();
}

// ── GAME LIFECYCLE ────────────────────────────────────────────────────────────
static uint32_t nextGameCounter() {
  uint32_t n = 1;
  if (xSemaphoreTake(sdMux, pdMS_TO_TICKS(500)) == pdTRUE) {
    File f = SD.open("/logs/next_game.txt", FILE_READ);
    if (f) { n = f.parseInt(); if (n < 1) n = 1; f.close(); }
    f = SD.open("/logs/next_game.txt", FILE_WRITE);
    if (f) { f.printf("%lu\n", (unsigned long)(n + 1)); f.close(); }
    xSemaphoreGive(sdMux);
  }
  return n;
}

void learnTableDistance() {
  if (!tofOk) return;
  const uint8_t N = 20;
  uint16_t r[N];
  for (uint8_t i = 0; i < N; i++) {
    if (xSemaphoreTake(wireMux, pdMS_TO_TICKS(100)) == pdTRUE) {
      r[i] = readTofMm();
      xSemaphoreGive(wireMux);
    } else r[i] = 0;
    vTaskDelay(pdMS_TO_TICKS(30));
  }
  // insertion sort → median
  for (uint8_t i = 1; i < N; i++) {
    uint16_t v = r[i]; int8_t j = i - 1;
    while (j >= 0 && r[j] > v) { r[j + 1] = r[j]; j--; }
    r[j + 1] = v;
  }
  uint16_t med = r[N / 2];
  if (med > 0 && xSemaphoreTake(stateMux, pdMS_TO_TICKS(50)) == pdTRUE) {
    g_state.tableDistMm = med;
    xSemaphoreGive(stateMux);
  }
  Serial.printf("[FSM] learned table distance: %u mm\n", med);
}

void gameStart() {
  uint32_t n = nextGameCounter();
  char gid[24];
  snprintf(gid, sizeof(gid), "game_%03lu", (unsigned long)n);

  if (xSemaphoreTake(sdMux, pdMS_TO_TICKS(500)) == pdTRUE) {
    char dir[48], log[56];
    snprintf(dir, sizeof(dir), "/shots/%s", gid);
    SD.mkdir(dir);
    snprintf(log, sizeof(log), "/logs/%s.jsonl", gid);
    char line[96];
    snprintf(line, sizeof(line), "{\"type\":\"start\",\"ms\":%lu}", (unsigned long)millis());
    sdAppendLine(log, line);
    xSemaphoreGive(sdMux);
  }

  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(50)) == pdTRUE) {
    strncpy(g_state.gameId, gid, sizeof(g_state.gameId));
    g_state.gameActive   = true;
    g_state.p1 = g_state.p2 = 0;
    g_state.statesCaptured = 0;
    g_state.gameStartMs  = millis();
    g_state.latestStateUrl[0] = 0;
    g_state.fsm = FSM_MOVING;
    g_state.placeActive = g_state.placeLocked = false;
    xSemaphoreGive(stateMux);
  }
  stillCount = 0;
  cooldownUntilMs = 0;
  learnTableDistance();
  evGameStarted = true;
  pushEvent("game_start", gid);
  Serial.printf("[GAME] started %s\n", gid);
}

void gameEnd() {
  char gid[24]; uint16_t p1, p2;
  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(50)) == pdTRUE) {
    strncpy(gid, g_state.gameId, sizeof(gid));
    p1 = g_state.p1; p2 = g_state.p2;
    g_state.gameActive = false;
    g_state.fsm = FSM_IDLE;
    g_state.placeActive = g_state.placeLocked = false;
    g_state.placeTargetUrl[0] = 0;
    xSemaphoreGive(stateMux);
  }
  if (xSemaphoreTake(sdMux, pdMS_TO_TICKS(500)) == pdTRUE) {
    char log[56], line[128];
    snprintf(log, sizeof(log), "/logs/%s.jsonl", gid);
    snprintf(line, sizeof(line), "{\"type\":\"end\",\"ms\":%lu,\"p1\":%u,\"p2\":%u}",
             (unsigned long)millis(), p1, p2);
    sdAppendLine(log, line);
    xSemaphoreGive(sdMux);
  }
  evGameEnded = true;
  pushEvent("game_end", gid);
  Serial.printf("[GAME] ended %s (%u-%u)\n", gid, p1, p2);
}

// ── CAPTURE ───────────────────────────────────────────────────────────────────
bool captureSettledState() {
  if (!camOk || !sdOk) return false;

  char gid[24]; uint16_t idx;
  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(50)) == pdTRUE) {
    strncpy(gid, g_state.gameId, sizeof(gid));
    idx = g_state.statesCaptured + 1;
    g_state.camMode = CAM_HIRES;
    xSemaphoreGive(stateMux);
  } else return false;

  if (xSemaphoreTake(camMux, pdMS_TO_TICKS(2000)) != pdTRUE) return false;

  // hi-res JPEG with white table illumination (user spec: ring lights the felt)
  camSwitch(PIXFORMAT_JPEG, FRAMESIZE_UXGA);
  strip.fill(strip.Color(80, 80, 80));
  strip.show();
  vTaskDelay(pdMS_TO_TICKS(150));

  camera_fb_t* fb = esp_camera_fb_get();
  bool ok = false;
  char base[64], url[80];
  snprintf(base, sizeof(base), "/shots/%s/state_%04u", gid, idx);
  snprintf(url,  sizeof(url),  "%s.jpg", base + 0);  // url path == sd path

  if (fb) {
    char jpgPath[72];
    snprintf(jpgPath, sizeof(jpgPath), "%s.jpg", base);
    if (xSemaphoreTake(sdMux, pdMS_TO_TICKS(2000)) == pdTRUE) {
      char dir[48];
      snprintf(dir, sizeof(dir), "/shots/%s", gid);
      SD.mkdir(dir);
      ok = sdWriteFile(jpgPath, fb->buf, fb->len);
      xSemaphoreGive(sdMux);
    }
    esp_camera_fb_return(fb);
  }
  strip.clear();
  strip.show();

  // gray thumbnail for Place mode (no JPEG decode needed later)
  camSwitch(PIXFORMAT_GRAYSCALE, FRAMESIZE_QQVGA);
  vTaskDelay(pdMS_TO_TICKS(100));
  fb = esp_camera_fb_get();
  if (fb && fb->format == PIXFORMAT_GRAYSCALE && fb->len >= GRAY_LEN) {
    char grayPath[72];
    snprintf(grayPath, sizeof(grayPath), "%s.gray", base);
    if (xSemaphoreTake(sdMux, pdMS_TO_TICKS(500)) == pdTRUE) {
      sdWriteFile(grayPath, fb->buf, GRAY_LEN);
      xSemaphoreGive(sdMux);
    }
  }
  if (fb) esp_camera_fb_return(fb);
  havePrev = false;

  // per-ball positions: RGB565 frame vs the empty-table color baseline,
  // results into the sidecar /shots/<g>/state_XXXX.json (+ the JSONL entry)
  char ballsJson[768] = "\"balls\":[]";
  const uint8_t* tableRgb = calibTableRgb();
  if (tableRgb) {
    camSwitch(PIXFORMAT_RGB565, FRAMESIZE_QQVGA);
    vTaskDelay(pdMS_TO_TICKS(100));
    fb = esp_camera_fb_get();
    if (fb && fb->format == PIXFORMAT_RGB565 && fb->len >= GRAY_LEN * 2) {
      static BallDetection balls[24];
      int nBalls = balltrackExtract(fb->buf, tableRgb, balls, 24);
      bool haveH = false;
      {
        float H[9];
        haveH = calibHomography(H);
      }
      int n = snprintf(ballsJson, sizeof(ballsJson), "\"balls\":[");
      for (int i = 0; i < nBalls && n < (int)sizeof(ballsJson) - 80; i++) {
        if (haveH) {
          n += snprintf(ballsJson + n, sizeof(ballsJson) - n,
            "%s{\"x\":%u,\"y\":%u,\"r\":%u,\"color\":\"%s\",\"count\":%u,"
            "\"xmm\":%.0f,\"ymm\":%.0f}",
            i ? "," : "", balls[i].x, balls[i].y, balls[i].r, balls[i].color,
            balls[i].count, balls[i].xmm, balls[i].ymm);
        } else {
          n += snprintf(ballsJson + n, sizeof(ballsJson) - n,
            "%s{\"x\":%u,\"y\":%u,\"r\":%u,\"color\":\"%s\",\"count\":%u}",
            i ? "," : "", balls[i].x, balls[i].y, balls[i].r, balls[i].color,
            balls[i].count);
        }
      }
      snprintf(ballsJson + n, sizeof(ballsJson) - n, "]");
      if (xSemaphoreTake(sdMux, pdMS_TO_TICKS(500)) == pdTRUE) {
        char sidePath[72];
        snprintf(sidePath, sizeof(sidePath), "%s.json", base);
        char side[800];
        snprintf(side, sizeof(side), "{\"file\":\"state_%04u.jpg\",%s}", idx, ballsJson);
        sdWriteFile(sidePath, (const uint8_t*)side, strlen(side));
        xSemaphoreGive(sdMux);
      }
      Serial.printf("[FSM] balltrack: %d balls\n", nBalls);
    }
    if (fb) esp_camera_fb_return(fb);
    camSwitch(PIXFORMAT_GRAYSCALE, FRAMESIZE_QQVGA);   // back to FSM mode
    havePrev = false;
  }

  // log entry
  if (xSemaphoreTake(sdMux, pdMS_TO_TICKS(500)) == pdTRUE) {
    char log[56], line[960];
    snprintf(log, sizeof(log), "/logs/%s.jsonl", gid);
    snprintf(line, sizeof(line),
             "{\"type\":\"state\",\"file\":\"state_%04u.jpg\",\"url\":\"%s.jpg\",\"ms\":%lu,%s}",
             idx, base, (unsigned long)millis(), ballsJson);
    sdAppendLine(log, line);
    xSemaphoreGive(sdMux);
  }

  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(50)) == pdTRUE) {
    if (ok) {
      g_state.statesCaptured = idx;
      snprintf(g_state.latestStateUrl, sizeof(g_state.latestStateUrl), "%s.jpg", base);
    }
    g_state.camMode = CAM_GRAY;
    xSemaphoreGive(stateMux);
  }
  xSemaphoreGive(camMux);

  if (ok) {
    evCaptureFlash = true;
    Serial.printf("[FSM] captured %s.jpg\n", base);
  }
  return ok;
}

// ── PLACE MODE ────────────────────────────────────────────────────────────────
bool placeSetTarget(const char* stateUrl) {
  // url "/shots/<g>/state_XXXX.jpg" → "/shots/<g>/state_XXXX.gray"
  char grayPath[96];
  strncpy(grayPath, stateUrl, sizeof(grayPath) - 1);
  grayPath[sizeof(grayPath) - 1] = 0;
  char* dot = strrchr(grayPath, '.');
  if (!dot) return false;
  strcpy(dot, ".gray");

  if (!targetGray) targetGray = (uint8_t*)ps_malloc(GRAY_LEN);
  if (!targetGray) return false;

  bool ok = false;
  if (xSemaphoreTake(sdMux, pdMS_TO_TICKS(500)) == pdTRUE) {
    File f = SD.open(grayPath, FILE_READ);
    if (f && f.size() >= GRAY_LEN) {
      ok = f.read(targetGray, GRAY_LEN) == GRAY_LEN;
    }
    if (f) f.close();
    xSemaphoreGive(sdMux);
  }
  if (ok && xSemaphoreTake(stateMux, pdMS_TO_TICKS(50)) == pdTRUE) {
    g_state.placeActive = true;
    g_state.placeLocked = false;
    g_state.placeDiff   = 1.0f;
    strncpy(g_state.placeTargetUrl, stateUrl, sizeof(g_state.placeTargetUrl));
    xSemaphoreGive(stateMux);
  }
  Serial.printf("[PLACE] target %s (%s)\n", stateUrl, ok ? "loaded" : "gray missing");
  return ok;
}

void placeClear() {
  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(50)) == pdTRUE) {
    g_state.placeActive = false;
    g_state.placeLocked = false;
    g_state.placeTargetUrl[0] = 0;
    xSemaphoreGive(stateMux);
  }
}

// ── FSM TASK ──────────────────────────────────────────────────────────────────
static void fsmTask(void* param) {
  (void)param;
  prevGray = (uint8_t*)ps_malloc(GRAY_LEN);

  // start camera in grayscale QQVGA for the detection loop
  if (xSemaphoreTake(camMux, pdMS_TO_TICKS(2000)) == pdTRUE) {
    camSwitch(PIXFORMAT_GRAYSCALE, FRAMESIZE_QQVGA);
    xSemaphoreGive(camMux);
  }

  uint8_t placeLockFrames = 0;

  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(180));  // ~5 fps

    if (xSemaphoreTake(camMux, pdMS_TO_TICKS(50)) != pdTRUE) continue;
    if (g_state.camMode != CAM_GRAY) {  // stream or capture owns the sensor
      xSemaphoreGive(camMux);
      havePrev = false;
      continue;
    }

    camera_fb_t* fb = esp_camera_fb_get();
    uint32_t changed = 0;
    float    placeMeanDiff = 1.0f;
    bool     grayOk = fb && fb->format == PIXFORMAT_GRAYSCALE && fb->len >= GRAY_LEN;

    if (grayOk) {
      if (havePrev) {
        for (int i = 0; i < GRAY_LEN; i++) {
          int d = (int)fb->buf[i] - (int)prevGray[i];
          if (d < 0) d = -d;
          if (d > DIFF_DELTA) changed++;
        }
      }
      memcpy(prevGray, fb->buf, GRAY_LEN);
      havePrev = true;

      if (g_state.placeActive && targetGray) {
        uint32_t sum = 0;
        for (int i = 0; i < GRAY_LEN; i++) {
          int d = (int)fb->buf[i] - (int)targetGray[i];
          if (d < 0) d = -d;
          sum += d;
        }
        placeMeanDiff = (float)sum / (float)GRAY_LEN / 255.0f;
      }
    }
    if (fb) esp_camera_fb_return(fb);
    xSemaphoreGive(camMux);

    // sensors (I2C bus shared with OLED — guard)
    uint16_t dist = 0;
    float    tilt = 999.0f;
    if (xSemaphoreTake(wireMux, pdMS_TO_TICKS(50)) == pdTRUE) {
      dist = readTofMm();
      tilt = readTiltDeg();
      xSemaphoreGive(wireMux);
    }

    if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(20)) != pdTRUE) continue;

    g_state.liveDistMm = dist;
    g_state.tiltDeg    = tilt;
    g_state.flatOk     = tilt < 10.0f;
    g_state.mountOk    = g_state.flatOk && g_state.tableDistMm >= 300 && g_state.tableDistMm <= 2500;
    g_state.tofClearOk = !(tofOk && dist > 0 &&
                           g_state.tableDistMm > 0 &&
                           dist < g_state.tableDistMm - g_settings.tofMarginMm);

    // place lock detection (independent of game FSM)
    if (g_state.placeActive) {
      g_state.placeDiff = placeMeanDiff;
      bool match = placeMeanDiff < (float)g_settings.placeThresh / 255.0f;
      if (match && !g_state.placeLocked) {
        if (++placeLockFrames >= 5) {
          g_state.placeLocked = true;
          evPlaceJustLocked = true;
        }
      } else if (!match) {
        placeLockFrames = 0;
        g_state.placeLocked = false;
      }
    }

    // capture FSM
    uint32_t now = millis();
    if (!g_state.gameActive) {
      g_state.fsm = FSM_IDLE;
      stillCount = 0;
    } else if (!g_state.mountOk) {
      stillCount = 0;  // hold; HUD shows CHECK MOUNT
    } else if (!g_state.tofClearOk || (float)changed / GRAY_LEN > g_settings.obstructFrac) {
      g_state.fsm = FSM_OBSTRUCTED;
      stillCount = 0;
    } else if (changed > g_settings.motionThresh) {
      g_state.fsm = FSM_MOVING;
      stillCount = 0;
    } else if (now >= cooldownUntilMs) {
      stillCount++;
      if (stillCount >= g_settings.settleFrames) {
        g_state.fsm = FSM_SETTLED;
        xSemaphoreGive(stateMux);
        captureSettledState();
        stillCount = 0;
        cooldownUntilMs = millis() + 3000;
        continue;
      }
      g_state.fsm = FSM_SETTLING;
    }
    xSemaphoreGive(stateMux);
  }
}

void startFsmTask() {
  xTaskCreatePinnedToCore(fsmTask, "fsm", 8192, NULL, 1, NULL, 1);
}
