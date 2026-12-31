/*
 * calibration.cpp — guided table calibration + Stage 3 hardware self-test
 *
 * Every table is different: cloth color, mount height (ball size in pixels),
 * lighting. The calibration wizard (driven from the web app) measures all of
 * this once and stores /config/calib.json on the SD card, re-applied at boot:
 *
 *   Step 1  POST /calibrate/start   (table must be EMPTY)
 *             - mount check (MPU6050 tilt < 10°, ToF distance 300–2500 mm)
 *             - learns table distance (median of 20 ToF readings)
 *             - captures empty-table baseline (mean of 8 gray frames)
 *             - samples cloth color (RGB565 center-region mean → HSV)
 *   Step 2  POST /calibrate/ball    (ONE ball placed at table center, repeatable)
 *             - diffs live gray frame vs baseline → largest blob = the ball
 *             - measures ball area/radius in px → scales motion threshold
 *             - samples ball color (RGB565 blob-region mean → HSV)
 *   Step 3  POST /calibrate/finish
 *             - derives motionThresh from measured ball area
 *             - locks camera exposure + white balance (hands entering the
 *               frame no longer cause brightness drift = false motion)
 *             - writes /config/calib.json
 *
 * Self-test: GET /selftest — verifies every subsystem Stage 3 depends on
 * (the Stage 1A/1B diagnostic sketches only cover bring-up hardware).
 */
#include <Arduino.h>
#include <FS.h>
#include <SD.h>
#include <esp_camera.h>
#include <math.h>
#include "shared.h"
#include "homography_logic.h"

void learnTableDistance();  // camera_fsm.cpp
void camSetGrayMode();      // camera_fsm.cpp (call with camMux held)

#define CALIB_PATH     "/config/calib.json"
#define BASELINE_PATH  "/config/baseline.gray"
#define TABLE_RGB_PATH "/config/table.rgb565"
#define MAX_BALL_SAMPLES 8

// standard pool table playing area (mm) — 7-foot table, matches
// TABLE_WIDTH_MM/TABLE_HEIGHT_MM in vision/billiards_tracker.py
#define TABLE_W_MM 1930.0f
#define TABLE_H_MM 1000.0f

struct Calibration {
  bool     valid = false;
  uint16_t tableDistMm = 0;
  float    tiltDeg = 999.0f;
  // cloth
  uint8_t  clothH = 0, clothS = 0, clothV = 0, lumaMean = 0;
  // ball measurements
  uint8_t  ballCount = 0;
  uint16_t ballRadiusPx[MAX_BALL_SAMPLES];
  uint8_t  ballH[MAX_BALL_SAMPLES], ballS[MAX_BALL_SAMPLES], ballV[MAX_BALL_SAMPLES];
  // derived + applied
  uint16_t motionThresh = 60;
  bool     exposureLocked = false;
  uint16_t aecValue = 0;
  // table corners (px, 160x120, order TL TR BR BL) + homography to table mm
  bool     homographyValid = false;
  float    cornersPx[8] = {0};
  float    H[9] = {0};
};

static Calibration g_calib;
static uint8_t*    baseline = nullptr;   // GRAY_LEN bytes, ps_malloc
static uint8_t*    tableRgb = nullptr;   // cached /config/table.rgb565 (color baseline)

// persist everything (calibrateFinish + corner setting both use this)
// call with sdMux HELD
static void calibSaveFile() {
  uint16_t r[MAX_BALL_SAMPLES];
  memcpy(r, g_calib.ballRadiusPx, g_calib.ballCount * sizeof(uint16_t));
  for (int i = 1; i < g_calib.ballCount; i++) {
    uint16_t v = r[i]; int j = i - 1;
    while (j >= 0 && r[j] > v) { r[j + 1] = r[j]; j--; }
    r[j + 1] = v;
  }
  uint16_t radius = g_calib.ballCount ? r[g_calib.ballCount / 2] : 0;
  File f = SD.open(CALIB_PATH, FILE_WRITE);
  if (!f) return;
  f.printf("{\"version\":2,\"table_dist_mm\":%u,\"tilt_deg\":%.1f,"
           "\"cloth\":{\"h\":%u,\"s\":%u,\"v\":%u,\"luma\":%u},"
           "\"ball_radius_px\":%u,\"ball_area_px\":%lu,\"balls_sampled\":%u,"
           "\"motion_thresh\":%u,\"exposure_locked\":%s,\"aec_value\":%u,",
           g_calib.tableDistMm, g_calib.tiltDeg,
           g_calib.clothH, g_calib.clothS, g_calib.clothV, g_calib.lumaMean,
           radius, (unsigned long)(PI * radius * radius), g_calib.ballCount,
           g_calib.motionThresh, g_calib.exposureLocked ? "true" : "false",
           g_calib.aecValue);
  f.print("\"ball_colors\":[");
  for (int i = 0; i < g_calib.ballCount; i++)
    f.printf("%s[%u,%u,%u]", i ? "," : "", g_calib.ballH[i], g_calib.ballS[i], g_calib.ballV[i]);
  f.print("],\"corners\":[");
  for (int i = 0; i < 8; i++)
    f.printf("%s%.1f", i ? "," : "", g_calib.cornersPx[i]);
  f.printf("],\"homography\":%s}\n", g_calib.homographyValid ? "true" : "false");
  f.close();
}

// ── COLOR HELPERS ─────────────────────────────────────────────────────────────
static void rgbToHsv(uint8_t r, uint8_t g, uint8_t b, uint8_t* h, uint8_t* s, uint8_t* v) {
  float rf = r / 255.0f, gf = g / 255.0f, bf = b / 255.0f;
  float mx = fmaxf(rf, fmaxf(gf, bf)), mn = fminf(rf, fminf(gf, bf));
  float d = mx - mn;
  float hue = 0;
  if (d > 0.0001f) {
    if (mx == rf)      hue = 60.0f * fmodf(((gf - bf) / d), 6.0f);
    else if (mx == gf) hue = 60.0f * (((bf - rf) / d) + 2.0f);
    else               hue = 60.0f * (((rf - gf) / d) + 4.0f);
    if (hue < 0) hue += 360.0f;
  }
  *h = (uint8_t)(hue / 2.0f);                    // OpenCV scale 0–179
  *s = mx < 0.0001f ? 0 : (uint8_t)(d / mx * 255.0f);
  *v = (uint8_t)(mx * 255.0f);
}

// mean RGB of a region in an RGB565 QQVGA frame
static void rgb565RegionMean(const uint8_t* buf, int x0, int y0, int x1, int y1,
                             uint8_t* r, uint8_t* g, uint8_t* b) {
  x0 = constrain(x0, 0, GRAY_W - 1); x1 = constrain(x1, 0, GRAY_W - 1);
  y0 = constrain(y0, 0, GRAY_H - 1); y1 = constrain(y1, 0, GRAY_H - 1);
  uint32_t sr = 0, sg = 0, sb = 0, n = 0;
  for (int y = y0; y <= y1; y++) {
    for (int x = x0; x <= x1; x++) {
      uint16_t px = ((const uint16_t*)buf)[y * GRAY_W + x];  // RGB565 LE
      sr += (px >> 11) & 0x1F;
      sg += (px >> 5) & 0x3F;
      sb += px & 0x1F;
      n++;
    }
  }
  if (!n) n = 1;
  *r = (uint8_t)((sr * 255) / (n * 31));
  *g = (uint8_t)((sg * 255) / (n * 63));
  *b = (uint8_t)((sb * 255) / (n * 31));
}

// ── CAMERA FRAME HELPERS (call with camMux held; leave camera back in gray) ───
static camera_fb_t* grabGray() {
  camSetGrayMode();
  return esp_camera_fb_get();
}

static camera_fb_t* grabColor() {
  sensor_t* s = esp_camera_sensor_get();
  s->set_pixformat(s, PIXFORMAT_RGB565);
  s->set_framesize(s, FRAMESIZE_QQVGA);
  for (int i = 0; i < 3; i++) {
    camera_fb_t* fb = esp_camera_fb_get();
    if (fb) esp_camera_fb_return(fb);
    vTaskDelay(pdMS_TO_TICKS(60));
  }
  return esp_camera_fb_get();
}

// ── STEP 1: START (empty table) ───────────────────────────────────────────────
// Returns JSON in out; ok=false on mount failure.
bool calibrateStart(char* out, size_t outLen, bool* ok) {
  *ok = false;
  if (!baseline) baseline = (uint8_t*)ps_malloc(GRAY_LEN);
  if (!baseline) { snprintf(out, outLen, "{\"ok\":false,\"error\":\"no PSRAM\"}"); return false; }

  // mount check first
  float tilt = 999.0f;
  uint16_t dist = 0;
  if (xSemaphoreTake(wireMux, pdMS_TO_TICKS(200)) == pdTRUE) {
    tilt = readTiltDeg();
    dist = readTofMm();
    xSemaphoreGive(wireMux);
  }
  if (tilt >= 10.0f || dist < 300 || dist > 2500) {
    snprintf(out, outLen,
      "{\"ok\":false,\"error\":\"mount\",\"tilt_deg\":%.1f,\"dist_mm\":%u,"
      "\"hint\":\"camera must point straight down, 300-2500mm from the cloth\"}",
      tilt, dist);
    return true;  // request handled, calibration refused
  }

  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(50)) == pdTRUE) {
    g_state.camMode = CAM_HIRES;  // pause FSM
    xSemaphoreGive(stateMux);
  }
  if (xSemaphoreTake(camMux, pdMS_TO_TICKS(3000)) != pdTRUE) {
    snprintf(out, outLen, "{\"ok\":false,\"error\":\"camera busy\"}");
    return false;
  }

  // baseline: mean of 8 gray frames
  memset(baseline, 0, GRAY_LEN);
  uint32_t lumaSum = 0;
  const int N = 8;
  uint32_t* acc32 = (uint32_t*)ps_malloc(GRAY_LEN * sizeof(uint32_t));
  if (acc32) memset(acc32, 0, GRAY_LEN * sizeof(uint32_t));
  for (int f = 0; f < N && acc32; f++) {
    camera_fb_t* fb = grabGray();
    if (fb && fb->format == PIXFORMAT_GRAYSCALE && fb->len >= GRAY_LEN) {
      for (int i = 0; i < GRAY_LEN; i++) acc32[i] += fb->buf[i];
    }
    if (fb) esp_camera_fb_return(fb);
    vTaskDelay(pdMS_TO_TICKS(80));
  }
  if (acc32) {
    for (int i = 0; i < GRAY_LEN; i++) {
      baseline[i] = (uint8_t)(acc32[i] / N);
      lumaSum += baseline[i];
    }
    free(acc32);
  }

  // cloth color: color frame, mean over center 60% (felt area, avoid rails).
  // The same frame is ALSO saved as the empty-table color baseline used by
  // ball tracking (/config/table.rgb565) — the table is guaranteed empty here.
  camera_fb_t* cf = grabColor();
  if (cf && cf->format == PIXFORMAT_RGB565 && cf->len >= GRAY_LEN * 2) {
    uint8_t r, g, b;
    rgb565RegionMean(cf->buf, GRAY_W / 5, GRAY_H / 5, GRAY_W * 4 / 5, GRAY_H * 4 / 5, &r, &g, &b);
    rgbToHsv(r, g, b, &g_calib.clothH, &g_calib.clothS, &g_calib.clothV);
    if (xSemaphoreTake(sdMux, pdMS_TO_TICKS(500)) == pdTRUE) {
      SD.mkdir("/config");
      File tf = SD.open(TABLE_RGB_PATH, FILE_WRITE);
      if (tf) { tf.write(cf->buf, GRAY_LEN * 2); tf.close(); }
      xSemaphoreGive(sdMux);
    }
  }
  if (cf) esp_camera_fb_return(cf);
  camSetGrayMode();
  xSemaphoreGive(camMux);

  g_calib.tableDistMm = dist;
  g_calib.tiltDeg     = tilt;
  g_calib.lumaMean    = (uint8_t)(lumaSum / GRAY_LEN);
  g_calib.ballCount   = 0;

  // persist baseline for this session (rewritten on finish too)
  if (xSemaphoreTake(sdMux, pdMS_TO_TICKS(500)) == pdTRUE) {
    SD.mkdir("/config");
    File f = SD.open(BASELINE_PATH, FILE_WRITE);
    if (f) { f.write(baseline, GRAY_LEN); f.close(); }
    xSemaphoreGive(sdMux);
  }

  learnTableDistance();
  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(50)) == pdTRUE) {
    g_state.tableDistMm = g_calib.tableDistMm;
    g_state.camMode = CAM_GRAY;
    xSemaphoreGive(stateMux);
  }

  *ok = true;
  snprintf(out, outLen,
    "{\"ok\":true,\"step\":1,\"tilt_deg\":%.1f,\"table_dist_mm\":%u,"
    "\"cloth\":{\"h\":%u,\"s\":%u,\"v\":%u,\"luma\":%u},"
    "\"next\":\"place ONE ball at the table center, then POST /calibrate/ball\"}",
    tilt, dist, g_calib.clothH, g_calib.clothS, g_calib.clothV, g_calib.lumaMean);
  return true;
}

// ── STEP 2: BALL MEASUREMENT (one ball on empty table) ───────────────────────
// Largest connected blob of |frame - baseline| > DIFF_DELTA.
// Union-find labeling with per-root accumulators: three O(N) passes.
static int32_t* ufParent = nullptr;  // negative = root with -memberCount trick unused; -1 plain

static int32_t ufFind(int32_t x) {
  int32_t r = x;
  while (ufParent[r] >= 0) r = ufParent[r];
  // path compression
  while (ufParent[x] >= 0) { int32_t n = ufParent[x]; ufParent[x] = r; x = n; }
  return r;
}

bool calibrateBall(char* out, size_t outLen, bool* ok) {
  *ok = false;
  if (!baseline) { snprintf(out, outLen, "{\"ok\":false,\"error\":\"run /calibrate/start first\"}"); return true; }

  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(50)) == pdTRUE) {
    g_state.camMode = CAM_HIRES;
    xSemaphoreGive(stateMux);
  }
  if (xSemaphoreTake(camMux, pdMS_TO_TICKS(3000)) != pdTRUE) {
    snprintf(out, outLen, "{\"ok\":false,\"error\":\"camera busy\"}");
    return false;
  }

  camera_fb_t* fb = grabGray();
  bool found = false;
  int bestArea = 0, bx0 = 0, by0 = 0, bx1 = 0, by1 = 0, bcx = 0, bcy = 0;

  if (fb && fb->format == PIXFORMAT_GRAYSCALE && fb->len >= GRAY_LEN) {
    uint8_t*  mask  = (uint8_t*) ps_malloc(GRAY_LEN);
    int32_t*  area  = (int32_t*) ps_malloc(GRAY_LEN * sizeof(int32_t));
    int32_t*  sumX  = (int32_t*) ps_malloc(GRAY_LEN * sizeof(int32_t));
    int32_t*  sumY  = (int32_t*) ps_malloc(GRAY_LEN * sizeof(int32_t));
    int16_t*  loX   = (int16_t*) ps_malloc(GRAY_LEN * sizeof(int16_t));
    int16_t*  hiX   = (int16_t*) ps_malloc(GRAY_LEN * sizeof(int16_t));
    int16_t*  loY   = (int16_t*) ps_malloc(GRAY_LEN * sizeof(int16_t));
    int16_t*  hiY   = (int16_t*) ps_malloc(GRAY_LEN * sizeof(int16_t));
    ufParent        = (int32_t*) ps_malloc(GRAY_LEN * sizeof(int32_t));

    if (mask && area && sumX && sumY && loX && hiX && loY && hiY && ufParent) {
      for (int i = 0; i < GRAY_LEN; i++) {
        int d = (int)fb->buf[i] - (int)baseline[i];
        if (d < 0) d = -d;
        mask[i] = d > DIFF_DELTA ? 1 : 0;
        ufParent[i] = -1;
        area[i] = sumX[i] = sumY[i] = 0;
      }
      // pass 1: union right + down neighbors
      for (int y = 0; y < GRAY_H; y++) {
        for (int x = 0; x < GRAY_W; x++) {
          int i = y * GRAY_W + x;
          if (!mask[i]) continue;
          if (x + 1 < GRAY_W && mask[i + 1]) {
            int32_t ra = ufFind(i), rb = ufFind(i + 1);
            if (ra != rb) ufParent[rb] = ra;
          }
          if (y + 1 < GRAY_H && mask[i + GRAY_W]) {
            int32_t ra = ufFind(i), rb = ufFind(i + GRAY_W);
            if (ra != rb) ufParent[rb] = ra;
          }
        }
      }
      // pass 2: accumulate per-root stats (roots initialized from first member)
      for (int y = 0; y < GRAY_H; y++) {
        for (int x = 0; x < GRAY_W; x++) {
          int i = y * GRAY_W + x;
          if (!mask[i]) continue;
          int32_t r = ufFind(i);
          if (area[r] == 0) { loX[r] = hiX[r] = x; loY[r] = hiY[r] = y; }
          area[r]++;
          sumX[r] += x; sumY[r] += y;
          if (x < loX[r]) loX[r] = x; if (x > hiX[r]) hiX[r] = x;
          if (y < loY[r]) loY[r] = y; if (y > hiY[r]) hiY[r] = y;
        }
      }
      // pass 3: pick the largest ball-shaped blob
      for (int i = 0; i < GRAY_LEN; i++) {
        if (!mask[i] || ufParent[i] >= 0) continue;  // roots only
        int a = area[i];
        int bw = hiX[i] - loX[i] + 1, bh = hiY[i] - loY[i] + 1;
        float fill = (float)a / (float)(bw * bh);
        float aspect = (float)bw / (float)bh;
        if (a > bestArea && a >= 15 && a <= 3000 &&
            fill > 0.45f && aspect > 0.6f && aspect < 1.7f) {
          found = true;
          bestArea = a;
          bx0 = loX[i]; by0 = loY[i]; bx1 = hiX[i]; by1 = hiY[i];
          bcx = sumX[i] / a; bcy = sumY[i] / a;
        }
      }
    }
    free(mask); free(area); free(sumX); free(sumY);
    free(loX); free(hiX); free(loY); free(hiY); free(ufParent);
    ufParent = nullptr;
  }
  if (fb) esp_camera_fb_return(fb);

  if (!found) {
    camSetGrayMode();
    xSemaphoreGive(camMux);
    if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(50)) == pdTRUE) {
      g_state.camMode = CAM_GRAY;
      xSemaphoreGive(stateMux);
    }
    snprintf(out, outLen,
      "{\"ok\":false,\"error\":\"no ball found\",\"hint\":\"place exactly ONE ball near the table center and keep your hand out of view\"}");
    return true;
  }

  // ball color from a color frame (scene unchanged — guided step)
  uint8_t bh = 0, bs = 0, bv = 0;
  camera_fb_t* cf = grabColor();
  if (cf && cf->format == PIXFORMAT_RGB565 && cf->len >= GRAY_LEN * 2) {
    int pad = 2;
    uint8_t r, g, b;
    rgb565RegionMean(cf->buf, bx0 + pad, by0 + pad, bx1 - pad, by1 - pad, &r, &g, &b);
    rgbToHsv(r, g, b, &bh, &bs, &bv);
  }
  if (cf) esp_camera_fb_return(cf);
  camSetGrayMode();
  xSemaphoreGive(camMux);
  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(50)) == pdTRUE) {
    g_state.camMode = CAM_GRAY;
    xSemaphoreGive(stateMux);
  }

  uint16_t radius = (uint16_t)sqrtf((float)bestArea / PI);
  if (g_calib.ballCount < MAX_BALL_SAMPLES) {
    uint8_t n = g_calib.ballCount++;
    g_calib.ballRadiusPx[n] = radius;
    g_calib.ballH[n] = bh; g_calib.ballS[n] = bs; g_calib.ballV[n] = bv;
  }
  *ok = true;
  snprintf(out, outLen,
    "{\"ok\":true,\"step\":2,\"sample\":%u,\"ball\":{\"area_px\":%d,\"radius_px\":%u,"
    "\"center\":[%d,%d],\"hsv\":[%u,%u,%u]},"
    "\"next\":\"move the SAME ball or another ball to center and repeat, or POST /calibrate/finish\"}",
    g_calib.ballCount, bestArea, radius, bcx, bcy, bh, bs, bv);
  return true;
}

// ── STEP 3: FINISH (derive thresholds, lock exposure, persist) ───────────────
bool calibrateFinish(char* out, size_t outLen, bool* ok) {
  *ok = false;
  if (!baseline || g_calib.ballCount == 0) {
    snprintf(out, outLen, "{\"ok\":false,\"error\":\"need at least one ball sample (step 2)\"}");
    return true;
  }
  // median ball radius
  uint16_t r[MAX_BALL_SAMPLES];
  memcpy(r, g_calib.ballRadiusPx, g_calib.ballCount * sizeof(uint16_t));
  for (int i = 1; i < g_calib.ballCount; i++) {
    uint16_t v = r[i]; int j = i - 1;
    while (j >= 0 && r[j] > v) { r[j + 1] = r[j]; j--; }
    r[j + 1] = v;
  }
  uint16_t radius = r[g_calib.ballCount / 2];
  uint32_t area = (uint32_t)(PI * radius * radius);

  // motion threshold: a ball rolling one diameter changes ~ its area in px.
  // Trip at 35% of that so slow rolls still register; clamp to sane range.
  g_calib.motionThresh = (uint16_t)constrain((int)(area * 35 / 100), 15, 400);

  // lock exposure + white balance against hands entering the frame
  sensor_t* s = esp_camera_sensor_get();
  if (s) {
    if (xSemaphoreTake(camMux, pdMS_TO_TICKS(1000)) == pdTRUE) {
      s->set_exposure_ctrl(s, 0);            // AEC off (freeze)
      s->set_whitebal(s, 0);                 // AWB off (freeze)
      g_calib.aecValue = s->status.aec_value;
      xSemaphoreGive(camMux);
    }
    g_calib.exposureLocked = true;
  }
  g_calib.valid = true;

  // apply derived settings live
  g_settings.motionThresh = g_calib.motionThresh;

  // persist
  if (xSemaphoreTake(sdMux, pdMS_TO_TICKS(500)) == pdTRUE) {
    SD.mkdir("/config");
    calibSaveFile();
    File bf = SD.open(BASELINE_PATH, FILE_WRITE);
    if (bf) { bf.write(baseline, GRAY_LEN); bf.close(); }
    xSemaphoreGive(sdMux);
  }

  *ok = true;
  snprintf(out, outLen,
    "{\"ok\":true,\"step\":3,\"applied\":{\"motion_thresh\":%u,\"ball_radius_px\":%u,"
    "\"exposure_locked\":true,\"aec_value\":%u},\"saved\":\"%s\"}",
    g_calib.motionThresh, radius, g_calib.aecValue, CALIB_PATH);
  return true;
}

// ── BOOT: load saved calibration ──────────────────────────────────────────────
void loadCalibration() {
  if (!sdOk) return;
  if (xSemaphoreTake(sdMux, pdMS_TO_TICKS(1000)) != pdTRUE) return;
  File f = SD.open(CALIB_PATH, FILE_READ);
  if (!f) { xSemaphoreGive(sdMux); return; }
  char buf[768];
  size_t n = f.read((uint8_t*)buf, sizeof(buf) - 1);
  f.close();
  buf[n] = 0;
  xSemaphoreGive(sdMux);

  // tiny naive parser (file is written by us, flat structure)
  const char* p;
  if ((p = strstr(buf, "\"motion_thresh\":")))  g_calib.motionThresh = (uint16_t)atoi(p + 16);
  if ((p = strstr(buf, "\"table_dist_mm\":"))) g_calib.tableDistMm  = (uint16_t)atoi(p + 16);
  if ((p = strstr(buf, "\"aec_value\":")))     g_calib.aecValue     = (uint16_t)atoi(p + 12);
  g_calib.exposureLocked = strstr(buf, "\"exposure_locked\":true") != NULL;
  g_calib.valid = g_calib.motionThresh > 0;

  // ball color samples: [[h,s,v],...]
  if ((p = strstr(buf, "\"ball_colors\":["))) {
    p += 15;
    g_calib.ballCount = 0;
    while (*p && *p != ']' && g_calib.ballCount < MAX_BALL_SAMPLES) {
      while (*p && *p != '[' && *p != ']') p++;
      if (*p != '[') break;
      p++;
      uint8_t i = g_calib.ballCount;
      g_calib.ballH[i] = (uint8_t)atoi(p);
      while (*p && *p != ',') p++; p++;
      g_calib.ballS[i] = (uint8_t)atoi(p);
      while (*p && *p != ',') p++; p++;
      g_calib.ballV[i] = (uint8_t)atoi(p);
      g_calib.ballCount++;
      while (*p && *p != ']') p++;
    }
  }
  // table corners + homography flag → recompute H
  bool cornersOk = false;
  if ((p = strstr(buf, "\"corners\":["))) {
    p += 11;
    cornersOk = true;
    for (int i = 0; i < 8 && cornersOk; i++) {
      char* end;
      g_calib.cornersPx[i] = strtof(p, &end);
      if (end == p) cornersOk = false;
      p = end;
      while (*p == ',' || *p == ' ') p++;
    }
  }
  g_calib.homographyValid = cornersOk &&
                            strstr(buf, "\"homography\":true") != NULL;
  if (g_calib.homographyValid) {
    static const float dst[8] = {0, 0, TABLE_W_MM, 0,
                                 TABLE_W_MM, TABLE_H_MM, 0, TABLE_H_MM};
    g_calib.homographyValid = homographyCompute(g_calib.cornersPx, dst, g_calib.H);
  }

  if (g_calib.valid) {
    g_settings.motionThresh = g_calib.motionThresh;
    if (g_calib.tableDistMm > 0 && xSemaphoreTake(stateMux, pdMS_TO_TICKS(50)) == pdTRUE) {
      g_state.tableDistMm = g_calib.tableDistMm;
      xSemaphoreGive(stateMux);
    }
    if (g_calib.exposureLocked) {
      sensor_t* s = esp_camera_sensor_get();
      if (s && xSemaphoreTake(camMux, pdMS_TO_TICKS(1000)) == pdTRUE) {
        s->set_exposure_ctrl(s, 0);
        s->set_aec_value(s, g_calib.aecValue);
        s->set_whitebal(s, 0);
        xSemaphoreGive(camMux);
      }
    }
    Serial.printf("[CALIB] loaded: motion_thresh=%u dist=%umm aec=%u\n",
                  g_calib.motionThresh, g_calib.tableDistMm, g_calib.aecValue);
  }
}

// ── SELF-TEST (Stage 3 readiness; complements Stage 1A/1B bring-up diags) ────
bool selfTest(char* out, size_t outLen) {
  bool camGray = false, camJpeg = false, sdRw = false;
  uint16_t dist = 0;
  float tilt = 999.0f;
  uint32_t freePsram = ESP.getFreePsramSize();

  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(50)) == pdTRUE) {
    g_state.camMode = CAM_HIRES;
    xSemaphoreGive(stateMux);
  }
  if (camOk && xSemaphoreTake(camMux, pdMS_TO_TICKS(3000)) == pdTRUE) {
    camera_fb_t* fb = grabGray();
    camGray = fb && fb->format == PIXFORMAT_GRAYSCALE && fb->len >= GRAY_LEN;
    if (fb) esp_camera_fb_return(fb);
    sensor_t* s = esp_camera_sensor_get();
    s->set_pixformat(s, PIXFORMAT_JPEG);
    s->set_framesize(s, FRAMESIZE_VGA);
    vTaskDelay(pdMS_TO_TICKS(100));
    fb = esp_camera_fb_get();
    camJpeg = fb && fb->format == PIXFORMAT_JPEG;
    if (fb) esp_camera_fb_return(fb);
    camSetGrayMode();
    xSemaphoreGive(camMux);
  }
  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(50)) == pdTRUE) {
    g_state.camMode = CAM_GRAY;
    xSemaphoreGive(stateMux);
  }

  if (sdOk && xSemaphoreTake(sdMux, pdMS_TO_TICKS(500)) == pdTRUE) {
    SD.mkdir("/config");
    File f = SD.open("/config/.selftest", FILE_WRITE);
    if (f) {
      uint8_t w[64]; memset(w, 0xA5, sizeof(w));
      f.write(w, sizeof(w));
      f.close();
      f = SD.open("/config/.selftest", FILE_READ);
      uint8_t r[64];
      sdRw = f && f.read(r, sizeof(r)) == sizeof(r) && r[0] == 0xA5;
      if (f) f.close();
      SD.remove("/config/.selftest");
    }
    xSemaphoreGive(sdMux);
  }

  if (xSemaphoreTake(wireMux, pdMS_TO_TICKS(200)) == pdTRUE) {
    dist = readTofMm();
    tilt = readTiltDeg();
    xSemaphoreGive(wireMux);
  }

  bool pass = camGray && camJpeg && sdRw && tofOk && mpuOk && oledOk;
  snprintf(out, outLen,
    "{\"pass\":%s,\"checks\":{\"camera_gray_mode\":%s,\"camera_jpeg_mode\":%s,"
    "\"sd_read_write\":%s,\"tof_ok\":%s,\"tof_dist_mm\":%u,"
    "\"mpu_ok\":%s,\"tilt_deg\":%.1f,\"oled_ok\":%s,\"amp_ok\":%s,"
    "\"free_psram\":%lu,\"calibration_loaded\":%s}}",
    pass ? "true" : "false",
    camGray ? "true" : "false", camJpeg ? "true" : "false",
    sdRw ? "true" : "false",
    tofOk ? "true" : "false", dist,
    mpuOk ? "true" : "false", tilt,
    oledOk ? "true" : "false", ampOk ? "true" : "false",
    (unsigned long)freePsram,
    g_calib.valid ? "true" : "false");
  return pass;
}

// ── BALL-TRACKING EXPORTS (used by balltrack.cpp) ─────────────────────────────
uint16_t calibBallRadiusPx() {
  if (!g_calib.ballCount) return 0;
  uint16_t r[MAX_BALL_SAMPLES];
  memcpy(r, g_calib.ballRadiusPx, g_calib.ballCount * sizeof(uint16_t));
  for (int i = 1; i < g_calib.ballCount; i++) {
    uint16_t v = r[i]; int j = i - 1;
    while (j >= 0 && r[j] > v) { r[j + 1] = r[j]; j--; }
    r[j + 1] = v;
  }
  return r[g_calib.ballCount / 2];
}

int calibBallColors(uint8_t* hs, uint8_t* ss, uint8_t* vs, int maxOut) {
  int n = g_calib.ballCount < maxOut ? g_calib.ballCount : maxOut;
  for (int i = 0; i < n; i++) { hs[i] = g_calib.ballH[i]; ss[i] = g_calib.ballS[i]; vs[i] = g_calib.ballV[i]; }
  return n;
}

bool calibHomography(float* H9) {
  if (!g_calib.homographyValid) return false;
  memcpy(H9, g_calib.H, 9 * sizeof(float));
  return true;
}

// empty-table color baseline for ball detection (cached after first read)
const uint8_t* calibTableRgb() {
  if (!sdOk) return nullptr;
  if (!tableRgb) tableRgb = (uint8_t*)ps_malloc(GRAY_LEN * 2);
  if (!tableRgb) return nullptr;
  static bool loaded = false;
  if (!loaded) {
    if (xSemaphoreTake(sdMux, pdMS_TO_TICKS(1000)) != pdTRUE) return nullptr;
    File f = SD.open(TABLE_RGB_PATH, FILE_READ);
    if (f && f.size() >= GRAY_LEN * 2) {
      loaded = f.read(tableRgb, GRAY_LEN * 2) == GRAY_LEN * 2;
    }
    if (f) f.close();
    xSemaphoreGive(sdMux);
  }
  return loaded ? tableRgb : nullptr;
}

// POST /calibrate/corners {"corners":[x0,y0,...,x3,y3]} (160x120 px, TL TR BR BL)
bool calibSetCorners(const float* px8, char* out, size_t outLen) {
  memcpy(g_calib.cornersPx, px8, 8 * sizeof(float));
  static const float dst[8] = {0, 0, TABLE_W_MM, 0,
                               TABLE_W_MM, TABLE_H_MM, 0, TABLE_H_MM};
  g_calib.homographyValid = homographyCompute(g_calib.cornersPx, dst, g_calib.H);
  if (!g_calib.homographyValid) {
    snprintf(out, outLen, "{\"ok\":false,\"error\":\"corners are degenerate (collinear or duplicated)\"}");
    return false;
  }
  if (xSemaphoreTake(sdMux, pdMS_TO_TICKS(500)) == pdTRUE) {
    calibSaveFile();
    xSemaphoreGive(sdMux);
  }
  snprintf(out, outLen, "{\"ok\":true,\"step\":4,\"homography\":true}");
  return true;
}
