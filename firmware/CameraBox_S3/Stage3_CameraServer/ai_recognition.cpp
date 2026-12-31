/*
 * ai_recognition.cpp — AI Object Recognition Box mode (APP_AIBOX)
 *
 * Fully offline, hosted on the box: no cloud, no internet, no phone needed.
 * Reuses the recognize.cpp Tier-1 pipeline (color-histogram + shape signature
 * matching against enrolled objects), with its own object DB on the SD card
 * at /models/objects.jsonl (separate from the escape game's DB).
 *
 * Use it: hold any object 20-40 cm in front of the lens. The box recognizes
 * it against everything it has been taught (enrolled), shows the name and
 * dominant color on the OLED, lights the ring in that color, and plays a
 * sound effect (/audio/found.wav or /audio/unknown.wav, chime fallback).
 *
 * Triggers:
 *   - automatic: an object held steady at 150-450 mm for ~1.5 s
 *   - manual: short press of the side button (D7)
 *   - API: POST /ai/recognize (web app)
 * Teaching: POST /ai/enroll {"name":"spoon"} while holding the object up
 * (the web app's AI chip has a Teach button).
 *
 * Tier 2 (optional, documented): a TFLite imagenet model on SD
 * /models/mobilenet_v1_int8.tflite is detected at boot and reported in
 * telemetry as tier2 "present(stub)" — inference glue is future work, the
 * Tier-1 pipeline above needs nothing.
 */
#include <Arduino.h>
#include <FS.h>
#include <SD.h>
#include <esp_camera.h>
#include <ESP_I2S.h>
#include <Adafruit_NeoPixel.h>
#include "shared.h"
#include "recognize.h"

extern Adafruit_NeoPixel strip;   // defined in .ino
extern I2SClass          i2sAmp;  // defined in .ino
void espNowHeartbeat();           // espnow_relay.cpp

#define AI_DB_PATH       "/models/objects.jsonl"
#define AI_MAX_OBJECTS   24
#define AI_NAME_LEN      24

// auto-trigger window (VL53L1X): an object this close, held this long
#define AI_TOF_NEAR_MM   150
#define AI_TOF_FAR_MM    450
#define AI_HOLD_MS       1500
#define AI_RESULT_MS     3500     // how long a result stays on ring/HUD

struct AiObject {
  uint8_t id;
  char    name[AI_NAME_LEN];
  EscSignature sig;
};

static AiObject  g_objects[AI_MAX_OBJECTS];
static uint8_t   g_objCount = 0;
static uint8_t   g_nextId   = 1;
static uint8_t*  g_baseline = nullptr;   // 160x120 RGB565 empty scene (color!)
static uint8_t*  g_frameBuf = nullptr;
static bool      g_tier2Present = false;

static bool      s_pending       = false;  // a trigger is armed
static uint32_t  s_resultSinceMs = 0;      // ring/HUD hold timer
static bool      s_resultShown   = false;
static uint32_t  s_tofSinceMs    = 0;      // auto-trigger stability timer
static bool      s_btnWasDown    = false;
static uint32_t  s_btnDownMs     = 0;
static uint32_t  s_lastHeartbeat = 0;

// ── CAMERA (same pattern as escape.cpp escCapture) ───────────────────────────
static bool aiCapture() {
  if (!camOk || !g_frameBuf) return false;
  if (xSemaphoreTake(camMux, pdMS_TO_TICKS(2000)) != pdTRUE) return false;
  sensor_t* s = esp_camera_sensor_get();
  if (s) {
    s->set_pixformat(s, PIXFORMAT_RGB565);
    s->set_framesize(s, FRAMESIZE_QQVGA);
    for (int i = 0; i < 3; i++) {  // flush stale frames so AE/AWB settle
      camera_fb_t* fb = esp_camera_fb_get();
      if (fb) esp_camera_fb_return(fb);
      vTaskDelay(pdMS_TO_TICKS(60));
    }
  }
  camera_fb_t* fb = esp_camera_fb_get();
  bool ok = false;
  if (fb && fb->format == PIXFORMAT_RGB565 && fb->len >= ESC_RGB565_LEN) {
    memcpy(g_frameBuf, fb->buf, ESC_RGB565_LEN);
    ok = true;
  }
  if (fb) esp_camera_fb_return(fb);
  xSemaphoreGive(camMux);
  return ok;
}

bool aiRecaptureBaseline() {
  if (!g_baseline || !aiCapture()) return false;
  memcpy(g_baseline, g_frameBuf, ESC_RGB565_LEN);
  Serial.println("[AI] baseline captured (RGB565)");
  return true;
}

// ── OBJECT DB (JSONL, same schema as escape.cpp / the mock) ──────────────────
static void saveDb() {
  if (xSemaphoreTake(sdMux, pdMS_TO_TICKS(1000)) != pdTRUE) return;
  SD.mkdir("/models");
  File f = SD.open(AI_DB_PATH, FILE_WRITE);
  if (f) {
    static char line[768];
    for (uint8_t i = 0; i < g_objCount; i++) {
      AiObject* o = &g_objects[i];
      int n = snprintf(line, sizeof(line), "{\"id\":%u,\"name\":\"%s\",\"hist\":[",
                       o->id, o->name);
      for (int k = 0; k < ESC_HIST_BINS; k++)
        n += snprintf(line + n, sizeof(line) - n, "%s%.4f", k ? "," : "", o->sig.hist[k]);
      n += snprintf(line + n, sizeof(line) - n, "],\"hu\":[");
      for (int k = 0; k < 7; k++)
        n += snprintf(line + n, sizeof(line) - n, "%s%.6e", k ? "," : "", o->sig.hu[k]);
      snprintf(line + n, sizeof(line) - n,
               "],\"aspect\":%.3f,\"extent\":%.3f,\"area\":%u,\"hue\":%d}",
               o->sig.aspect, o->sig.extent, o->sig.area, o->sig.hue);
      f.println(line);
    }
    f.close();
  }
  xSemaphoreGive(sdMux);
}

static bool parseFloatArray(const char* line, const char* key, float* out, int n) {
  char needle[16];
  snprintf(needle, sizeof(needle), "\"%s\":[", key);
  const char* p = strstr(line, needle);
  if (!p) return false;
  p += strlen(needle);
  for (int i = 0; i < n; i++) {
    char* end;
    out[i] = strtof(p, &end);
    if (end == p) return false;
    p = end;
    while (*p == ',' || *p == ' ') p++;
  }
  return true;
}

static void loadDb() {
  if (xSemaphoreTake(sdMux, pdMS_TO_TICKS(1000)) != pdTRUE) return;
  File f = SD.open(AI_DB_PATH, FILE_READ);
  if (f) {
    while (f.available() && g_objCount < AI_MAX_OBJECTS) {
      String line = f.readStringUntil('\n');
      line.trim();
      if (!line.length()) continue;
      AiObject* o = &g_objects[g_objCount];
      memset(o, 0, sizeof(*o));
      const char* L = line.c_str();
      const char* p;
      if (!(p = strstr(L, "\"id\":"))) continue;
      o->id = (uint8_t)atoi(p + 5);
      if (!(p = strstr(L, "\"name\":\""))) continue;
      p += 8;
      const char* e = strchr(p, '"');
      if (!e) continue;
      size_t nl = min((size_t)(e - p), sizeof(o->name) - 1);
      memcpy(o->name, p, nl);
      if (!parseFloatArray(L, "hist", o->sig.hist, ESC_HIST_BINS)) continue;
      if (!parseFloatArray(L, "hu", o->sig.hu, 7)) continue;
      if ((p = strstr(L, "\"aspect\":"))) o->sig.aspect = strtof(p + 9, nullptr);
      if ((p = strstr(L, "\"extent\":"))) o->sig.extent = strtof(p + 9, nullptr);
      if ((p = strstr(L, "\"area\":")))   o->sig.area   = (uint16_t)atoi(p + 7);
      if ((p = strstr(L, "\"hue\":")))    o->sig.hue    = (int16_t)atoi(p + 6);
      g_objCount++;
      if (o->id >= g_nextId) g_nextId = o->id + 1;
    }
    f.close();
  }
  xSemaphoreGive(sdMux);
  Serial.printf("[AI] object DB: %u enrolled\n", g_objCount);
}

// ── AUDIO (WAV splicing, same format as escape: 16 kHz mono 16-bit) ──────────
static bool playWavIfExists(const char* path) {
  if (!ampOk || !sdOk) return false;
  bool played = false;
  if (xSemaphoreTake(sdMux, pdMS_TO_TICKS(500)) == pdTRUE) {
    File f = SD.open(path, FILE_READ);
    if (f) {
      uint8_t hdr[44];
      if (f.read(hdr, 44) == 44 && hdr[0] == 'R' && hdr[1] == 'I' &&
          hdr[2] == 'F' && hdr[3] == 'F') {
        static int16_t chunk[512];
        int n;
        while ((n = f.read((uint8_t*)chunk, sizeof(chunk))) > 0) {
          i2sAmp.write((uint8_t*)chunk, n);
        }
        played = true;
      }
      f.close();
    }
    xSemaphoreGive(sdMux);
  }
  return played;
}

// ── RING (hue of the seen object, or red for unknown) ────────────────────────
static void ringSolid(uint8_t r, uint8_t g, uint8_t b) {
  strip.fill(strip.Color(r, g, b));
  strip.show();
}

static void hueToRgb(int16_t hue, uint8_t* r, uint8_t* g, uint8_t* b) {
  // hue 0-179 (OpenCV scale) → rough RGB for the ring
  if (hue < 0) { *r = *g = *b = SAFE_LED_BRI; return; }
  int h = hue * 2;                       // 0-358
  *r = *g = *b = 0;
  if (h < 60 || h >= 300) *r = SAFE_LED_BRI;
  if (h >= 60 && h < 180)  *g = SAFE_LED_BRI;
  if (h >= 180 && h < 300) *b = SAFE_LED_BRI;
  if (h >= 300 || h < 60)  { /* red-dominant */ }
  if (h >= 40 && h < 120)  *r = SAFE_LED_BRI / 2;  // yellowish blend
  if (h >= 160 && h < 220) *g = SAFE_LED_BRI / 2;  // cyan-ish blend
  if (h >= 260 && h < 330) *r = SAFE_LED_BRI / 2;  // purple-ish blend
}

// ── RECOGNITION ───────────────────────────────────────────────────────────────
static void aiRunRecognition() {
  s_pending = false;
  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(50)) == pdTRUE) {
    g_state.aiBusy = true;
    xSemaphoreGive(stateMux);
  }
  strip.fill(strip.Color(SAFE_LED_BRI, SAFE_LED_BRI, SAFE_LED_BRI));  // illumination
  strip.show();

  bool ok = aiCapture();
  EscSignature sig;
  bool haveSig = ok && escExtractSignature(g_frameBuf, g_baseline, &sig);

  const char* bestName = nullptr;
  float bestConf = 0.0f;
  const char* colorName = "unknown";
  if (haveSig) {
    colorName = escColorName(sig.hue);
    for (uint8_t i = 0; i < g_objCount; i++) {
      float c = escScore(&sig, &g_objects[i].sig);
      if (c > bestConf) { bestConf = c; bestName = g_objects[i].name; }
    }
  }
  bool found = bestName && bestConf >= ESC_MATCH_MIN_CONF;

  {
    uint8_t r, g, b;
    if (found) hueToRgb(sig.hue, &r, &g, &b);
    else { r = SAFE_LED_BRI; g = 0; b = 0; }
    ringSolid(r, g, b);
  }

  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(50)) == pdTRUE) {
    g_state.aiBusy  = false;
    g_state.aiFound = found;
    g_state.aiConf  = (uint8_t)(bestConf * 255.0f);
    strncpy(g_state.aiLabel, found ? bestName : "", sizeof(g_state.aiLabel) - 1);
    strncpy(g_state.aiColor, haveSig ? colorName : "", sizeof(g_state.aiColor) - 1);
    xSemaphoreGive(stateMux);
  }
  s_resultSinceMs = millis();
  s_resultShown   = true;

  if (found) {
    if (!playWavIfExists("/audio/found.wav")) {
      playToneHz(784.0f, 80); delay(30); playToneHz(1046.5f, 120);
    }
    char detail[48];
    snprintf(detail, sizeof(detail), "%s %.0f%%", bestName, bestConf * 100.0f);
    pushEvent("ai_recognize", detail);
    Serial.printf("[AI] recognized %s (conf %.2f, color %s)\n", bestName, bestConf, colorName);
  } else {
    if (!playWavIfExists("/audio/unknown.wav")) {
      playToneHz(311.1f, 120); delay(40); playToneHz(233.1f, 180);
    }
    pushEvent("ai_unknown", haveSig ? colorName : "nothing");
    Serial.printf("[AI] no match (%s, best conf %.2f)\n",
                  haveSig ? colorName : "nothing in view", bestConf);
  }
}

// ── PUBLIC API ────────────────────────────────────────────────────────────────
bool aiRecognizeArm() {
  if (s_pending) return false;
  s_pending = true;
  return true;
}

bool aiEnrollSync(const char* name, char* outJson, size_t outLen) {
  if (!g_baseline) aiRecaptureBaseline();
  if (!g_baseline || g_objCount >= AI_MAX_OBJECTS) {
    snprintf(outJson, outLen, "{\"ok\":false,\"error\":\"%s\"}",
             !g_baseline ? "no baseline" : "object DB full");
    return false;
  }
  if (!aiCapture()) {
    snprintf(outJson, outLen, "{\"ok\":false,\"error\":\"camera capture failed\"}");
    return false;
  }
  EscSignature sig;
  if (!escExtractSignature(g_frameBuf, g_baseline, &sig)) {
    snprintf(outJson, outLen, "{\"ok\":false,\"status\":\"no_object\",\"error\":\"no object in view\"}");
    return false;
  }
  AiObject* o = &g_objects[g_objCount++];
  o->id = g_nextId++;
  strncpy(o->name, name, sizeof(o->name) - 1);
  o->sig = sig;
  saveDb();
  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(50)) == pdTRUE) {
    g_state.aiObjectCount = g_objCount;
    xSemaphoreGive(stateMux);
  }
  char detail[40];
  snprintf(detail, sizeof(detail), "%u:%s", o->id, o->name);
  pushEvent("ai_enroll", detail);
  snprintf(outJson, outLen,
           "{\"ok\":true,\"status\":\"ok\",\"id\":%u,\"name\":\"%s\",\"hue\":%d,\"area\":%u}",
           o->id, o->name, o->sig.hue, o->sig.area);
  Serial.printf("[AI] enrolled #%u '%s' hue=%d area=%u\n", o->id, o->name, o->sig.hue, o->sig.area);
  return true;
}

int aiObjectsJson(char* out, size_t outLen) {
  size_t used = snprintf(out, outLen, "{\"objects\":[");
  for (uint8_t i = 0; i < g_objCount && used < outLen - 96; i++) {
    used += snprintf(out + used, outLen - used, "%s{\"id\":%u,\"name\":\"%s\",\"hue\":%d,\"area\":%u}",
                     i ? "," : "", g_objects[i].id, g_objects[i].name,
                     g_objects[i].sig.hue, g_objects[i].sig.area);
  }
  used += snprintf(out + used, outLen - used, "]}");
  return used;
}

bool aiDeleteObject(int id) {
  for (uint8_t i = 0; i < g_objCount; i++) {
    if (g_objects[i].id != id) continue;
    for (uint8_t k = i; k + 1 < g_objCount; k++) g_objects[k] = g_objects[k + 1];
    g_objCount--;
    saveDb();
    if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(50)) == pdTRUE) {
      g_state.aiObjectCount = g_objCount;
      xSemaphoreGive(stateMux);
    }
    return true;
  }
  return false;
}

// ── INIT + TICK ───────────────────────────────────────────────────────────────
void aiInit() {
  if (!g_frameBuf) g_frameBuf = (uint8_t*)ps_malloc(ESC_RGB565_LEN);
  if (!g_baseline) g_baseline = (uint8_t*)ps_malloc(ESC_RGB565_LEN);
  loadDb();
  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(50)) == pdTRUE) {
    g_state.aiObjectCount = g_objCount;
    xSemaphoreGive(stateMux);
  }
  aiRecaptureBaseline();   // empty view assumed at boot
  if (sdOk) {
    if (xSemaphoreTake(sdMux, pdMS_TO_TICKS(500)) == pdTRUE) {
      g_tier2Present = SD.exists("/models/mobilenet_v1_int8.tflite");
      xSemaphoreGive(sdMux);
    }
  }
  Serial.printf("[AI] recognition box ready: %u objects, tier2 %s\n",
                g_objCount, g_tier2Present ? "present(stub)" : "absent");
}

void aiTick() {
  uint32_t now = millis();

  // side button short press → recognize (long hold = menu reboot, handled in loop)
  bool down = digitalRead(PIN_BTN) == LOW;
  if (down && !s_btnWasDown) s_btnDownMs = now;
  if (!down && s_btnWasDown) {
    if (now - s_btnDownMs < 2500) aiRecognizeArm();
  }
  s_btnWasDown = down;

  // auto trigger: object held steady in the ToF window
  uint16_t dist = 0;
  if (xSemaphoreTake(wireMux, pdMS_TO_TICKS(20)) == pdTRUE) {
    dist = readTofMm();
    xSemaphoreGive(wireMux);
  }
  if (dist >= AI_TOF_NEAR_MM && dist <= AI_TOF_FAR_MM) {
    if (!s_tofSinceMs) s_tofSinceMs = now;
    else if (now - s_tofSinceMs >= AI_HOLD_MS) {
      s_tofSinceMs = 0;
      aiRecognizeArm();
    }
  } else {
    s_tofSinceMs = 0;
  }

  if (s_pending && !s_resultShown) aiRunRecognition();
  else if (s_pending) s_pending = false;   // let the previous result finish showing

  // clear the result ring after AI_RESULT_MS
  if (s_resultShown && now - s_resultSinceMs >= AI_RESULT_MS) {
    s_resultShown = false;
    strip.clear();
    strip.show();
  }

  // keep the Remote/heartbeat link alive (CAM OK on the Remote OLED)
  if (now - s_lastHeartbeat >= 2000) {
    s_lastHeartbeat = now;
    espNowHeartbeat();
  }
}
