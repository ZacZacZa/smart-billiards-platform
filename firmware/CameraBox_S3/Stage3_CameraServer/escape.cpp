/*
 * escape.cpp — APP_COMPANION mode: Escape Game perception + feedback box
 *
 * Owns, in companion mode:
 *   - enrolled object DB on SD (/escape/objects.jsonl, same schema as the mock)
 *   - verify FSM: ToF 150-450 mm object watch → RGB565 capture → recognize.cpp
 *     judge (color / enrolled object / imagenet-stub) → result + ring + audio
 *   - enroll (teach-in): capture signature of a held-up object, append to DB
 *   - ESP-NOW EscapePacket handling (queue-drained, never blocks the recv cb)
 *   - LED ring patterns + spoken feedback (WAV splicing from /audio/)
 *
 * HTTP semantics mirror vision/mock_camera_box.py exactly, so webapp/escape.js
 * runs against mock and hardware unchanged.
 */
#include <Arduino.h>
#include <FS.h>
#include <SD.h>
#include <esp_now.h>
#include <esp_camera.h>
#include <ESP_I2S.h>
#include <Adafruit_NeoPixel.h>
#include "shared.h"
#include "recognize.h"

extern Adafruit_NeoPixel strip;   // defined in .ino
extern I2SClass          i2sAmp;  // defined in .ino

void espNowHeartbeat();           // espnow_relay.cpp

#define ESC_DB_PATH      "/escape/objects.jsonl"
#define ESC_TOF_MIN_MM   150      // object trigger window (spec: 20-40 cm + margin)
#define ESC_TOF_MAX_MM   450
#define ESC_ENROLL_DEF_TIMEOUT_MS  15000
#define ESC_VERIFY_DEF_TIMEOUT_MS  30000
#define ESC_PKT_QUEUE_LEN  4

static const uint8_t BROADCAST_MAC[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// ── OBJECT DB ─────────────────────────────────────────────────────────────────
struct EscObject {
  uint8_t id;
  char    name[ESC_TEXT_LEN];
  EscSignature sig;
};
static EscObject g_objects[ESC_MAX_OBJECTS];
static uint8_t   g_objCount = 0;
static uint8_t   g_nextId   = 1;
static uint8_t*  g_baseline = nullptr;   // 160x120 RGB565 of the empty scene (NOT luma:
                                         // colored props can be luma-identical to the
                                         // background — see escExtractSignature)
static uint8_t*  g_frameBuf = nullptr;   // RGB565 capture buffer

// ── ASYNC FSM STATE ───────────────────────────────────────────────────────────
static bool     s_verifyActive   = false;
static bool     s_verifyToRemote = false;  // result goes out as ESC_VERIFY_RESULT
static uint8_t  s_riddleId       = 0;
static uint32_t s_verifyDeadline = 0;

static bool     s_enrollActive   = false;
static char     s_enrollName[ESC_TEXT_LEN] = "";
static uint32_t s_enrollDeadline = 0;

// ESP-NOW packet queue (filled in recv callback, drained in escapeTick)
static EscapePacket s_pktQueue[ESC_PKT_QUEUE_LEN];
static volatile uint8_t s_pktHead = 0, s_pktTail = 0;

static uint32_t s_seq = 0;

// ── SMALL HELPERS ─────────────────────────────────────────────────────────────
template <typename F>
static void stateUpdate(F fn) {
  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(50)) == pdTRUE) {
    fn(&g_state);
    xSemaphoreGive(stateMux);
  }
}

static uint16_t tofNow() {
  uint16_t d = 0;
  if (xSemaphoreTake(wireMux, pdMS_TO_TICKS(30)) == pdTRUE) {
    d = readTofMm();
    xSemaphoreGive(wireMux);
  }
  return d;
}

static bool objectInRange(uint16_t d) {
  return tofOk && d >= ESC_TOF_MIN_MM && d <= ESC_TOF_MAX_MM;
}

// ── CAMERA (companion mode owns the sensor; no billiards FSM runs) ───────────
static bool escCapture() {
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

static bool captureBaseline() {
  if (!g_baseline || !escCapture()) return false;
  memcpy(g_baseline, g_frameBuf, ESC_RGB565_LEN);   // color baseline (see header comment)
  Serial.println("[ESC] baseline captured (RGB565)");
  return true;
}

bool escapeRecaptureBaseline() { return captureBaseline(); }

// ── OBJECT DB PERSISTENCE (same JSONL schema as the mock) ────────────────────
static void saveDb() {
  if (xSemaphoreTake(sdMux, pdMS_TO_TICKS(1000)) != pdTRUE) return;
  SD.mkdir("/escape");
  File f = SD.open(ESC_DB_PATH, FILE_WRITE);
  if (f) {
    static char line[768];
    for (uint8_t i = 0; i < g_objCount; i++) {
      EscObject* o = &g_objects[i];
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
  File f = SD.open(ESC_DB_PATH, FILE_READ);
  if (f) {
    while (f.available() && g_objCount < ESC_MAX_OBJECTS) {
      String line = f.readStringUntil('\n');
      line.trim();
      if (!line.length()) continue;
      EscObject* o = &g_objects[g_objCount];
      memset(o, 0, sizeof(*o));
      const char* L = line.c_str();
      const char* p;
      char needle[16];
      snprintf(needle, sizeof(needle), "\"id\":");
      if (!(p = strstr(L, needle))) continue;
      o->id = (uint8_t)atoi(p + strlen(needle));
      snprintf(needle, sizeof(needle), "\"name\":\"");
      if (!(p = strstr(L, needle))) continue;
      p += strlen(needle);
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
  Serial.printf("[ESC] object DB: %u enrolled\n", g_objCount);
}

// ── AUDIO (WAV splicing; README §12 recipe: 16 kHz mono 16-bit) ──────────────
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

static void playSuccess() {
  if (!playWavIfExists("/audio/success.wav")) {
    playToneHz(1046.5f, 70); delay(40); playToneHz(1568.0f, 110);
  }
}

static void playMiss(const char* label) {
  bool said = playWavIfExists("/audio/not_looking_for.wav");
  if (label && label[0]) {
    char path[48];
    snprintf(path, sizeof(path), "/audio/obj_%s.wav", label);
    said = playWavIfExists(path) || said;
  }
  if (!said) { playToneHz(311.1f, 120); delay(40); playToneHz(233.1f, 180); }
}

// ── RING ──────────────────────────────────────────────────────────────────────
void escapeSetRing(uint8_t pattern, uint8_t r, uint8_t g, uint8_t b) {
  stateUpdate([&](SharedState* s) {
    s->escRingPattern = pattern;
    s->escRingR = r; s->escRingG = g; s->escRingB = b;
  });
}

static void renderRing() {
  SharedState s;
  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(10)) == pdTRUE) { s = g_state; xSemaphoreGive(stateMux); }
  else return;
  uint32_t now = millis();
  const uint8_t B = SAFE_LED_BRI;
  auto scaled = [&](uint8_t c) { return (uint8_t)((uint16_t)c * B / 255); };
  switch (s.escRingPattern) {
    case ESC_RING_SOLID:
      strip.fill(strip.Color(scaled(s.escRingR), scaled(s.escRingG), scaled(s.escRingB)));
      break;
    case ESC_RING_PULSE_WHITE: {
      uint8_t v = (uint8_t)((sinf(now / 300.0f) * 0.5f + 0.5f) * B);
      strip.fill(strip.Color(v, v, v));
      break;
    }
    case ESC_RING_SPIN_CYAN: {
      strip.clear();
      uint8_t pos = (now / 80) % NUM_LEDS;
      strip.setPixelColor(pos, strip.Color(0, B, B));
      strip.setPixelColor((pos + NUM_LEDS - 1) % NUM_LEDS, strip.Color(0, B / 4, B / 4));
      break;
    }
    case ESC_RING_FLASH_GREEN:
      strip.fill((now / 300) % 2 ? strip.Color(0, B, 0) : 0);
      break;
    case ESC_RING_FLASH_RED:
      strip.fill((now / 300) % 2 ? strip.Color(B, 0, 0) : 0);
      break;
    case ESC_RING_RAINBOW:
      for (uint16_t i = 0; i < NUM_LEDS; i++) {
        strip.setPixelColor(i, strip.ColorHSV((uint16_t)(now * 8 + i * (65536 / NUM_LEDS)), 255, B));
      }
      break;
    default:
      strip.clear();
      break;
  }
  strip.show();
}

// ── ESP-NOW OUTPUT ────────────────────────────────────────────────────────────
static void sendPacket(EscapePacket* p) {
  p->senderRole = 2;
  p->seqId = ++s_seq;
  esp_now_send(BROADCAST_MAC, (const uint8_t*)p, sizeof(EscapePacket));
}

static void sendVerifyResult(uint8_t riddleId, uint8_t status, const char* label, float conf) {
  EscapePacket p = {};
  p.msgType = ESC_VERIFY_RESULT;
  p.id = riddleId;
  p.status = status;
  p.confidence = (uint8_t)constrain((int)(conf * 255.0f), 0, 255);
  strncpy(p.text, label ? label : "", ESC_TEXT_LEN - 1);
  sendPacket(&p);
}

static void sendEnrollResult(uint8_t status, uint8_t id, int16_t hue, uint16_t area) {
  EscapePacket p = {};
  p.msgType = ESC_ENROLL_RESULT;
  p.id = id;
  p.status = status;
  p.hue = (uint8_t)constrain(hue, 0, 179);
  p.blobArea = area;
  sendPacket(&p);
}

// ── VERIFY FSM ────────────────────────────────────────────────────────────────
bool escapeVerifyArm(uint8_t riddleId, uint8_t judge, const char* target, uint32_t timeoutMs) {
  if (s_verifyActive) return false;   // busy
  s_verifyActive = true;
  s_riddleId = riddleId;
  s_verifyDeadline = millis() + (timeoutMs ? timeoutMs : ESC_VERIFY_DEF_TIMEOUT_MS);
  stateUpdate([&](SharedState* s) {
    s->escVerify = ESC_VSTATUS_PENDING;
    s->escJudge = judge;
    strncpy(s->escTarget, target ? target : "", ESC_TEXT_LEN - 1);
    s->escTarget[ESC_TEXT_LEN - 1] = 0;
    s->escLabel[0] = 0;
    s->escConf = 0;
  });
  escapeSetRing(ESC_RING_PULSE_WHITE, 255, 255, 255);
  return true;
}

static void finishVerify(uint8_t status, const char* label, float conf) {
  s_verifyActive = false;
  stateUpdate([&](SharedState* s) {
    s->escVerify = status;
    strncpy(s->escLabel, label ? label : "", ESC_TEXT_LEN - 1);
    s->escLabel[ESC_TEXT_LEN - 1] = 0;
    s->escConf = (uint8_t)constrain((int)(conf * 255.0f), 0, 255);
  });
  char detail[64];
  snprintf(detail, sizeof(detail), "%s:%s", status == ESC_VSTATUS_MATCH ? "match" :
           status == ESC_VSTATUS_NO_MATCH ? "no_match" :
           status == ESC_VSTATUS_TIMEOUT ? "timeout" : "error",
           label ? label : "");
  pushEvent("escape_verify", detail);
  Serial.printf("[ESC] verify: %s (conf %.2f)\n", detail, conf);

  if (status == ESC_VSTATUS_MATCH) {
    escapeSetRing(ESC_RING_FLASH_GREEN, 0, 220, 0);
    playSuccess();
  } else if (status == ESC_VSTATUS_NO_MATCH) {
    escapeSetRing(ESC_RING_FLASH_RED, 220, 0, 0);
    playMiss(label);
  } else {
    escapeSetRing(ESC_RING_OFF, 0, 0, 0);
  }
  if (s_verifyToRemote) {
    s_verifyToRemote = false;
    sendVerifyResult(s_riddleId, status, label, conf);
  }
}

static void tickVerify() {
  if (!s_verifyActive) return;
  if ((int32_t)(millis() - s_verifyDeadline) >= 0) {
    finishVerify(ESC_VSTATUS_TIMEOUT, "", 0.0f);
    return;
  }
  uint16_t d = tofNow();
  if (!objectInRange(d)) return;   // keep waiting for an object

  uint8_t judge = 0;
  char target[ESC_TEXT_LEN];
  stateUpdate([&](SharedState* s) {
    judge = s->escJudge;
    strncpy(target, s->escTarget, ESC_TEXT_LEN);
  });

  if (!g_baseline && !captureBaseline()) {   // no baseline yet (boot capture failed)
    finishVerify(ESC_VSTATUS_ERROR, "no baseline", 0.0f);
    return;
  }
  if (!escCapture()) {
    finishVerify(ESC_VSTATUS_ERROR, "capture failed", 0.0f);
    return;
  }
  escapeSetRing(ESC_RING_SPIN_CYAN, 0, 200, 200);   // processing

  EscSignature sig;
  if (!escExtractSignature(g_frameBuf, g_baseline, &sig)) return;  // noise, keep waiting

  if (judge == ESC_JUDGE_OBJECT) {
    // identify-then-judge: nearest enrolled object, labeled even on a miss
    const EscObject* best = nullptr;
    float bestConf = 0.0f;
    for (uint8_t i = 0; i < g_objCount; i++) {
      float conf = escScore(&sig, &g_objects[i].sig);
      if (conf > bestConf) { best = &g_objects[i]; bestConf = conf; }
    }
    if (!best || bestConf < ESC_MATCH_MIN_CONF) {
      finishVerify(ESC_VSTATUS_NO_MATCH, "", bestConf);
    } else {
      bool match = strncmp(best->name, target, ESC_TEXT_LEN) == 0;
      finishVerify(match ? ESC_VSTATUS_MATCH : ESC_VSTATUS_NO_MATCH, best->name, bestConf);
    }
  } else if (judge == ESC_JUDGE_COLOR) {
    const char* color = escColorName(sig.hue);
    float conf = sig.hue >= 0 ? 0.9f : 0.0f;
    bool match = sig.hue >= 0 && strncmp(color, target, ESC_TEXT_LEN) == 0;
    finishVerify(match ? ESC_VSTATUS_MATCH : ESC_VSTATUS_NO_MATCH, color, conf);
  } else {
    // imagenet: Tier 2 hook — TFLite build only (TFLITE_ENABLED, see Stage 2)
    finishVerify(ESC_VSTATUS_ERROR, "imagenet off", 0.0f);
  }
}

// ── ENROLL ────────────────────────────────────────────────────────────────────
// core shared by the synchronous HTTP path and the async ESP-NOW path
static int enrollCore(const char* name, uint8_t* outStatus, int16_t* outHue, uint16_t* outArea) {
  if (g_objCount >= ESC_MAX_OBJECTS) { *outStatus = ESC_ENROLL_FULL; return -1; }
  if (!g_baseline && !captureBaseline()) { *outStatus = ESC_ENROLL_ERROR; return -1; }
  if (!escCapture()) { *outStatus = ESC_ENROLL_ERROR; return -1; }
  EscSignature sig;
  if (!escExtractSignature(g_frameBuf, g_baseline, &sig)) {
    *outStatus = ESC_ENROLL_NO_OBJECT;
    return -1;
  }
  EscObject* o = &g_objects[g_objCount++];
  o->id = g_nextId++;
  strncpy(o->name, name, sizeof(o->name) - 1);
  o->name[sizeof(o->name) - 1] = 0;
  o->sig = sig;
  saveDb();
  stateUpdate([&](SharedState* s) { s->escObjectCount = g_objCount; });
  *outStatus = ESC_ENROLL_OK;
  *outHue = sig.hue;
  *outArea = sig.area;
  char detail[48];
  snprintf(detail, sizeof(detail), "%u:%s", o->id, o->name);
  pushEvent("escape_enroll", detail);
  Serial.printf("[ESC] enrolled #%u '%s' hue=%d area=%u\n", o->id, o->name, sig.hue, sig.area);
  return o->id;
}

// blocking enroll for the HTTP handler: waits up to timeoutMs for an object
bool escapeEnrollSync(const char* name, uint32_t timeoutMs, char* outJson, size_t outLen) {
  uint32_t deadline = millis() + (timeoutMs ? timeoutMs : ESC_ENROLL_DEF_TIMEOUT_MS);
  uint16_t d = tofNow();
  while (!objectInRange(d)) {
    if ((int32_t)(millis() - deadline) >= 0) {
      snprintf(outJson, outLen, "{\"ok\":false,\"status\":\"no_object\",\"error\":\"nothing in ToF range\"}");
      return false;
    }
    vTaskDelay(pdMS_TO_TICKS(100));
    d = tofNow();
  }
  uint8_t st = ESC_ENROLL_ERROR;
  int16_t hue = -1;
  uint16_t area = 0;
  int id = enrollCore(name, &st, &hue, &area);
  if (id < 0) {
    const char* err = st == ESC_ENROLL_FULL ? "object DB full (24)" :
                      st == ESC_ENROLL_NO_OBJECT ? "no object found in frame" : "enroll error";
    snprintf(outJson, outLen, "{\"ok\":false,\"status\":\"%s\",\"error\":\"%s\"}",
             st == ESC_ENROLL_FULL ? "full" : st == ESC_ENROLL_NO_OBJECT ? "no_object" : "error", err);
    return false;
  }
  snprintf(outJson, outLen,
           "{\"ok\":true,\"status\":\"ok\",\"id\":%d,\"name\":\"%s\",\"hue\":%d,\"area\":%u}",
           id, name, hue, area);
  return true;
}

// async enroll for ESP-NOW (result leaves as ESC_ENROLL_RESULT)
static void tickEnroll() {
  if (!s_enrollActive) return;
  if ((int32_t)(millis() - s_enrollDeadline) >= 0) {
    s_enrollActive = false;
    sendEnrollResult(ESC_ENROLL_NO_OBJECT, 0, 0, 0);
    return;
  }
  if (!objectInRange(tofNow())) return;
  s_enrollActive = false;
  uint8_t st = ESC_ENROLL_ERROR;
  int16_t hue = -1;
  uint16_t area = 0;
  int id = enrollCore(s_enrollName, &st, &hue, &area);
  sendEnrollResult(st, id < 0 ? 0 : (uint8_t)id, hue, area);
}

// ── OBJECT LIST / DELETE ──────────────────────────────────────────────────────
int escapeObjectsJson(char* out, size_t outLen) {
  size_t n = snprintf(out, outLen, "{\"objects\":[");
  for (uint8_t i = 0; i < g_objCount && n < outLen - 96; i++) {
    n += snprintf(out + n, outLen - n, "%s{\"id\":%u,\"name\":\"%s\",\"hue\":%d,\"area\":%u}",
                  i ? "," : "", g_objects[i].id, g_objects[i].name,
                  g_objects[i].sig.hue, g_objects[i].sig.area);
  }
  n += snprintf(out + n, outLen - n, "]}");
  return (int)n;
}

bool escapeDeleteObject(int id) {
  for (uint8_t i = 0; i < g_objCount; i++) {
    if (g_objects[i].id == id) {
      memmove(&g_objects[i], &g_objects[i + 1], (g_objCount - i - 1) * sizeof(EscObject));
      g_objCount--;
      saveDb();
      stateUpdate([&](SharedState* s) { s->escObjectCount = g_objCount; });
      return true;
    }
  }
  return false;
}

// ── ESP-NOW INPUT (queue-drained) ─────────────────────────────────────────────
void escapeOnPacket(const EscapePacket* pkt) {
  // called from the ESP-NOW recv callback — only queue, never block
  uint8_t next = (s_pktHead + 1) % ESC_PKT_QUEUE_LEN;
  if (next == s_pktTail) return;   // full, drop
  memcpy(&s_pktQueue[s_pktHead], pkt, sizeof(EscapePacket));
  s_pktHead = next;
}

static void drainPackets() {
  while (s_pktTail != s_pktHead) {
    EscapePacket p;
    memcpy(&p, &s_pktQueue[s_pktTail], sizeof(EscapePacket));
    s_pktTail = (s_pktTail + 1) % ESC_PKT_QUEUE_LEN;

    switch (p.msgType) {
      case ESC_BADGE_EVENT:
        escapeSetRing(p.useLed ? ESC_RING_SOLID : ESC_RING_OFF, p.r, p.g, p.b);
        if (p.audioCueId) {
          char path[40];
          snprintf(path, sizeof(path), "/audio/cue_%u.wav", p.audioCueId);
          playWavIfExists(path);
        }
        pushEvent("escape_badge", p.text);
        break;
      case ESC_VERIFY_REQ:
        if (escapeVerifyArm(p.id, p.judge, p.text, p.timeoutMs)) {
          s_verifyToRemote = true;
        } else {
          sendVerifyResult(p.id, ESC_VSTATUS_BUSY, "", 0.0f);
        }
        break;
      case ESC_ENROLL_REQ:
        if (s_enrollActive) {
          sendEnrollResult(ESC_ENROLL_ERROR, 0, 0, 0);
        } else {
          s_enrollActive = true;
          strncpy(s_enrollName, p.text, sizeof(s_enrollName) - 1);
          s_enrollDeadline = millis() + (p.timeoutMs ? p.timeoutMs : ESC_ENROLL_DEF_TIMEOUT_MS);
        }
        break;
      case ESC_RING_CMD:
        escapeSetRing(p.ringPattern, p.r, p.g, p.b);
        break;
      default:
        break;
    }
  }
}

// ── INIT + TICK ───────────────────────────────────────────────────────────────
void escapeInit() {
  if (!g_frameBuf) g_frameBuf = (uint8_t*)ps_malloc(ESC_RGB565_LEN);
  if (!g_baseline) g_baseline = (uint8_t*)ps_malloc(ESC_RGB565_LEN);  // color, not luma
  loadDb();
  stateUpdate([](SharedState* s) { s->escObjectCount = g_objCount; });
  captureBaseline();   // empty scene assumed at boot
  Serial.printf("[ESC] companion ready: %u objects, baseline %s\n",
                g_objCount, g_baseline ? "ok" : "MISSING");
}

void escapeTick() {
  renderRing();
  drainPackets();
  tickVerify();
  tickEnroll();
  // DiagPacket heartbeat so the Remote keeps showing CAM OK in companion mode
  static uint32_t lastHb = 0;
  if (millis() - lastHb > 2000) {
    lastHb = millis();
    espNowHeartbeat();
  }
}
