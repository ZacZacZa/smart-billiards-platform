/*
 * http_api.cpp — HTTP API + static web app server (esp_http_server)
 *
 * Port 80: API + static files from SD (/www for the app, /shots for captures).
 * Port 81: MJPEG stream (long-lived connection, separate httpd instance so it
 *          never blocks API requests — same pattern as esp32-camera example).
 *
 * Endpoint shapes mirror vision/mock_camera_box.py so the web app and the
 * Python tracker work against either backend unchanged.
 */
#include <Arduino.h>
#include <FS.h>
#include <SD.h>
#include <esp_http_server.h>
#include <esp_camera.h>
#include "shared.h"

// from camera_fsm.cpp
void gameStart();
void gameEnd();
bool placeSetTarget(const char* stateUrl);
void placeClear();
void camSetGrayMode();
void camSetStreamMode();

// from calibration.cpp
bool calibrateStart(char* out, size_t outLen, bool* ok);
bool calibrateBall(char* out, size_t outLen, bool* ok);
bool calibrateFinish(char* out, size_t outLen, bool* ok);
bool selfTest(char* out, size_t outLen);

static const char* CT_JSON = "application/json";

// ── SMALL HELPERS ─────────────────────────────────────────────────────────────
static void cors(httpd_req_t* req) {
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
}

static esp_err_t sendJson(httpd_req_t* req, const char* json, int code = 200) {
  httpd_resp_set_status(req, code == 200 ? "200 OK" : (code == 404 ? "404 Not Found" : "400 Bad Request"));
  httpd_resp_set_type(req, CT_JSON);
  cors(req);
  return httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
}

static bool jsonFindInt(const char* body, const char* key, long* out) {
  char needle[24];
  snprintf(needle, sizeof(needle), "\"%s\":", key);
  const char* p = strstr(body, needle);
  if (!p) return false;
  *out = atol(p + strlen(needle));
  return true;
}

static bool jsonFindStr(const char* body, const char* key, char* out, size_t outLen) {
  char needle[24];
  snprintf(needle, sizeof(needle), "\"%s\":", key);
  const char* p = strstr(body, needle);
  if (!p) return false;
  p += strlen(needle);
  while (*p == ' ') p++;
  if (*p != '"') return false;
  p++;
  const char* e = strchr(p, '"');
  if (!e) return false;
  size_t n = min((size_t)(e - p), outLen - 1);
  memcpy(out, p, n);
  out[n] = 0;
  return true;
}

static int readBody(httpd_req_t* req, char* buf, size_t bufLen) {
  int total = req->content_len;
  if (total <= 0) { buf[0] = 0; return 0; }
  if ((size_t)total >= bufLen) total = bufLen - 1;
  int got = httpd_req_recv(req, buf, total);
  if (got <= 0) { buf[0] = 0; return 0; }
  buf[got] = 0;
  return got;
}

static const char* contentTypeFor(const char* path) {
  const char* dot = strrchr(path, '.');
  if (!dot) return "application/octet-stream";
  if (!strcmp(dot, ".html")) return "text/html";
  if (!strcmp(dot, ".js"))   return "text/javascript";
  if (!strcmp(dot, ".css"))  return "text/css";
  if (!strcmp(dot, ".json")) return "application/json";
  if (!strcmp(dot, ".webmanifest")) return "application/manifest+json";
  if (!strcmp(dot, ".png"))  return "image/png";
  if (!strcmp(dot, ".jpg") || !strcmp(dot, ".jpeg")) return "image/jpeg";
  if (!strcmp(dot, ".ico"))  return "image/x-icon";
  if (!strcmp(dot, ".svg"))  return "image/svg+xml";
  return "application/octet-stream";
}

static esp_err_t serveSdFile(httpd_req_t* req, const char* sdPath) {
  if (!sdOk) return sendJson(req, "{\"error\":\"no SD\"}", 400);
  esp_err_t res = ESP_FAIL;
  if (xSemaphoreTake(sdMux, pdMS_TO_TICKS(2000)) == pdTRUE) {
    File f = SD.open(sdPath, FILE_READ);
    if (f) {
      httpd_resp_set_type(req, contentTypeFor(sdPath));
      cors(req);
      static uint8_t chunk[2048];
      int n;
      res = ESP_OK;
      while (res == ESP_OK && (n = f.read(chunk, sizeof(chunk))) > 0) {
        res = httpd_resp_send_chunk(req, (const char*)chunk, n);
      }
      if (res == ESP_OK) httpd_resp_send_chunk(req, NULL, 0);
      f.close();
    }
    xSemaphoreGive(sdMux);
  }
  if (res != ESP_OK) {
    httpd_resp_set_status(req, "404 Not Found");
    res = httpd_resp_send(req, "not found", HTTPD_RESP_USE_STRLEN);
  }
  return res;
}

// ── GET HANDLERS ──────────────────────────────────────────────────────────────
static esp_err_t hTelemetry(httpd_req_t* req) {
  SharedState s;
  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(50)) == pdTRUE) { s = g_state; xSemaphoreGive(stateMux); }

  static char json[1024];
  char gamePart[256];
  if (s.gameActive) {
    snprintf(gamePart, sizeof(gamePart),
      "{\"active\":true,\"id\":\"%s\",\"p1\":%u,\"p2\":%u,\"started_epoch\":0,\"elapsed_s\":%lu}",
      s.gameId, s.p1, s.p2, (unsigned long)((millis() - s.gameStartMs) / 1000));
  } else {
    strcpy(gamePart, "null");
  }
  snprintf(json, sizeof(json),
    "{\"fw\":\"stage3-box\",\"mode\":\"%s\",\"fsm\":\"%s\",\"states_captured\":%u,"
    "\"latest_state\":\"%s\","
    "\"imu\":{\"pitch_deg\":%.1f,\"roll_deg\":0.0,\"flat_ok\":%s},"
    "\"tof\":{\"dist_mm\":%u,\"table_dist_mm\":%u,\"clear_ok\":%s},"
    "\"mount_ok\":%s,"
    "\"battery\":{\"pct\":%u,\"v_mv\":%u,\"est\":true},"
    "\"place\":{\"active\":%s,\"target\":\"%s\",\"diff\":%.3f,\"locked\":%s},"
    "\"game\":%s}",
    appName(g_appMode), fsmName(s.fsm), s.statesCaptured, s.latestStateUrl,
    -s.tiltDeg, s.flatOk ? "true" : "false",
    s.liveDistMm, s.tableDistMm, s.tofClearOk ? "true" : "false",
    s.mountOk ? "true" : "false",
    s.batteryPct, 3300 + s.batteryPct * 9,
    s.placeActive ? "true" : "false", s.placeTargetUrl, s.placeDiff,
    s.placeLocked ? "true" : "false",
    gamePart);
  return sendJson(req, json);
}

static esp_err_t hFrame(httpd_req_t* req) {
  if (!camOk) {
    httpd_resp_set_status(req, "503 Service Unavailable");
    return httpd_resp_send(req, "no camera", HTTPD_RESP_USE_STRLEN);
  }
  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(50)) == pdTRUE) {
    g_state.camMode = CAM_STREAM;
    xSemaphoreGive(stateMux);
  }
  esp_err_t res = ESP_FAIL;
  if (xSemaphoreTake(camMux, pdMS_TO_TICKS(2000)) == pdTRUE) {
    camSetStreamMode();
    camera_fb_t* fb = esp_camera_fb_get();
    if (fb) {
      httpd_resp_set_type(req, "image/jpeg");
      cors(req);
      res = httpd_resp_send(req, (const char*)fb->buf, fb->len);
      esp_camera_fb_return(fb);
    }
    camSetGrayMode();
    xSemaphoreGive(camMux);
  }
  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(50)) == pdTRUE) {
    g_state.camMode = CAM_GRAY;
    xSemaphoreGive(stateMux);
  }
  return res;
}

static esp_err_t hStateLatest(httpd_req_t* req) {
  char url[96];
  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(50)) == pdTRUE) {
    strncpy(url, g_state.latestStateUrl, sizeof(url));
    xSemaphoreGive(stateMux);
  }
  if (!url[0]) return sendJson(req, "{\"error\":\"no state captured yet\"}", 404);
  return serveSdFile(req, url);
}

static esp_err_t hHistory(httpd_req_t* req) {
  char q[64] = {0};
  char game[32] = {0};
  if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK) {
    httpd_query_key_value(q, "game", game, sizeof(game));
  }
  static char json[1536];
  size_t used = 0;

  if (xSemaphoreTake(sdMux, pdMS_TO_TICKS(2000)) != pdTRUE) {
    return sendJson(req, "{\"error\":\"sd busy\"}", 400);
  }
  if (game[0]) {
    // states of one game, from the /shots/<game>/ directory listing
    used += snprintf(json + used, sizeof(json) - used, "{\"game\":\"%s\",\"states\":[", game);
    char dir[48];
    snprintf(dir, sizeof(dir), "/shots/%s", game);
    File d = SD.open(dir);
    bool first = true;
    if (d) {
      File f;
      while ((f = d.openNextFile())) {
        const char* name = f.name();
        size_t ln = strlen(name);
        if (ln > 4 && !strcmp(name + ln - 4, ".jpg") && used < sizeof(json) - 160) {
          used += snprintf(json + used, sizeof(json) - used,
                           "%s{\"file\":\"%s\",\"epoch\":0,\"url\":\"/shots/%s/%s\"}",
                           first ? "" : ",", name, game, name);
          first = false;
        }
        f.close();
      }
      d.close();
    }
    used += snprintf(json + used, sizeof(json) - used, "]}");
  } else {
    // games list from /logs/*.jsonl
    used += snprintf(json + used, sizeof(json) - used, "{\"games\":[");
    File d = SD.open("/logs");
    bool first = true;
    if (d) {
      File f;
      while ((f = d.openNextFile())) {
        const char* name = f.name();
        size_t ln = strlen(name);
        if (ln > 6 && !strcmp(name + ln - 6, ".jsonl") &&
            strncmp(name, "game_", 5) == 0 && used < sizeof(json) - 200) {
          char gid[32];
          strncpy(gid, name, ln - 6);
          gid[ln - 6] = 0;
          // count states
          uint16_t cnt = 0;
          char dir[48];
          snprintf(dir, sizeof(dir), "/shots/%s", gid);
          File sd2 = SD.open(dir);
          if (sd2) {
            File sf;
            while ((sf = sd2.openNextFile())) {
              size_t sl = strlen(sf.name());
              if (sl > 4 && !strcmp(sf.name() + sl - 4, ".jpg")) cnt++;
              sf.close();
            }
            sd2.close();
          }
          used += snprintf(json + used, sizeof(json) - used,
                           "%s{\"id\":\"%s\",\"states\":%u,\"active\":%s}",
                           first ? "" : ",", gid, cnt,
                           (g_state.gameActive && !strcmp(g_state.gameId, gid)) ? "true" : "false");
          first = false;
        }
        f.close();
      }
      d.close();
    }
    used += snprintf(json + used, sizeof(json) - used, "]}");
  }
  xSemaphoreGive(sdMux);
  return sendJson(req, json);
}

static esp_err_t hEvents(httpd_req_t* req) {
  static char buf[1536];
  drainEventsJson(buf, sizeof(buf));
  return sendJson(req, buf);
}

static esp_err_t hStatic(httpd_req_t* req) {
  if (strstr(req->uri, "..")) {
    httpd_resp_set_status(req, "403 Forbidden");
    return httpd_resp_send(req, "forbidden", HTTPD_RESP_USE_STRLEN);
  }
  char path[128];
  if (!strcmp(req->uri, "/")) {
    strcpy(path, "/www/index.html");
  } else if (!strncmp(req->uri, "/shots/", 7)) {
    strncpy(path, req->uri, sizeof(path) - 1);
    path[sizeof(path) - 1] = 0;
  } else {
    snprintf(path, sizeof(path), "/www%s", req->uri);
  }
  return serveSdFile(req, path);
}

// ── POST HANDLERS ─────────────────────────────────────────────────────────────
static esp_err_t hGameStart(httpd_req_t* req) {
  gameStart();
  char gid[24] = "";
  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(50)) == pdTRUE) {
    strncpy(gid, g_state.gameId, sizeof(gid));
    xSemaphoreGive(stateMux);
  }
  char json[64];
  snprintf(json, sizeof(json), "{\"ok\":true,\"game\":\"%s\"}", gid);
  return sendJson(req, json);
}

static esp_err_t hGameEnd(httpd_req_t* req) {
  gameEnd();
  return sendJson(req, "{\"ok\":true}");
}

static esp_err_t hCommand(httpd_req_t* req) {
  char body[256];
  readBody(req, body, sizeof(body));
  long v;
  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(50)) == pdTRUE) {
    if (g_state.gameActive) {
      if (jsonFindInt(body, "p1", &v)) g_state.p1 = (uint16_t)constrain(v, 0, 999);
      if (jsonFindInt(body, "p2", &v)) g_state.p2 = (uint16_t)constrain(v, 0, 999);
    }
    xSemaphoreGive(stateMux);
  }
  if (strstr(body, "\"chime\":true")) playToneHz(1318.5f, 100, 7000);
  return sendJson(req, "{\"ok\":true}");
}

static esp_err_t hSettings(httpd_req_t* req) {
  char body[256];
  readBody(req, body, sizeof(body));
  long v;
  if (jsonFindInt(body, "tof_margin_mm", &v))  g_settings.tofMarginMm  = (uint16_t)constrain(v, 20, 2000);
  if (jsonFindInt(body, "motion_thresh", &v))  g_settings.motionThresh = (uint16_t)constrain(v, 5, 5000);
  if (jsonFindInt(body, "settle_frames", &v))  g_settings.settleFrames = (uint16_t)constrain(v, 2, 100);
  char json[160];
  snprintf(json, sizeof(json),
           "{\"ok\":true,\"settings\":{\"tof_margin_mm\":%u,\"motion_thresh\":%u,\"settle_frames\":%u}}",
           g_settings.tofMarginMm, g_settings.motionThresh, g_settings.settleFrames);
  return sendJson(req, json);
}

static esp_err_t hPlaceTarget(httpd_req_t* req) {
  char body[256], url[96];
  readBody(req, body, sizeof(body));
  if (!jsonFindStr(body, "state", url, sizeof(url)) || strncmp(url, "/shots/", 7) != 0) {
    return sendJson(req, "{\"ok\":false,\"error\":\"bad state url\"}", 400);
  }
  bool ok = placeSetTarget(url);
  return sendJson(req, ok ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"state gray not found\"}", ok ? 200 : 404);
}

static esp_err_t hPlaceClear(httpd_req_t* req) {
  placeClear();
  return sendJson(req, "{\"ok\":true}");
}

static esp_err_t hRecalibrate(httpd_req_t* req) {
  learnTableDistance();
  char json[80];
  snprintf(json, sizeof(json), "{\"ok\":true,\"table_dist_mm\":%u}", g_state.tableDistMm);
  return sendJson(req, json);
}

static esp_err_t hCalibStart(httpd_req_t* req) {
  static char buf[512]; bool ok = false;
  calibrateStart(buf, sizeof(buf), &ok);
  return sendJson(req, buf, ok ? 200 : 400);
}
static esp_err_t hCalibBall(httpd_req_t* req) {
  static char buf[512]; bool ok = false;
  calibrateBall(buf, sizeof(buf), &ok);
  return sendJson(req, buf, ok ? 200 : 400);
}
static esp_err_t hCalibFinish(httpd_req_t* req) {
  static char buf[512]; bool ok = false;
  calibrateFinish(buf, sizeof(buf), &ok);
  return sendJson(req, buf, ok ? 200 : 400);
}
static esp_err_t hSelfTest(httpd_req_t* req) {
  static char buf[768];
  selfTest(buf, sizeof(buf));
  return sendJson(req, buf);
}

// ── MJPEG STREAM (port 81) ────────────────────────────────────────────────────
static esp_err_t hStream(httpd_req_t* req) {
  if (!camOk) {
    httpd_resp_set_status(req, "503 Service Unavailable");
    return httpd_resp_send(req, "no camera", HTTPD_RESP_USE_STRLEN);
  }
  httpd_resp_set_type(req, "multipart/x-mixed-replace;boundary=frame");
  httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
  cors(req);

  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(50)) == pdTRUE) {
    g_state.camMode = CAM_STREAM;
    xSemaphoreGive(stateMux);
  }
  if (xSemaphoreTake(camMux, pdMS_TO_TICKS(2000)) == pdTRUE) {
    camSetStreamMode();  // JPEG VGA + frame flush (holds camMux inside)
    xSemaphoreGive(camMux);
  }

  char part[96];
  esp_err_t res = ESP_OK;
  while (res == ESP_OK) {
    if (xSemaphoreTake(camMux, pdMS_TO_TICKS(1000)) != pdTRUE) continue;
    camera_fb_t* fb = esp_camera_fb_get();
    xSemaphoreGive(camMux);
    if (!fb) continue;
    int hlen = snprintf(part, sizeof(part),
                        "--frame\r\nContent-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n",
                        (unsigned)fb->len);
    res = httpd_resp_send_chunk(req, part, hlen);
    if (res == ESP_OK) res = httpd_resp_send_chunk(req, (const char*)fb->buf, fb->len);
    if (res == ESP_OK) res = httpd_resp_send_chunk(req, "\r\n", 2);
    esp_camera_fb_return(fb);
    vTaskDelay(pdMS_TO_TICKS(100));  // ~10 fps
  }

  // client disconnected → back to detection mode
  if (xSemaphoreTake(camMux, pdMS_TO_TICKS(2000)) == pdTRUE) {
    camSetGrayMode();
    xSemaphoreGive(camMux);
  }
  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(50)) == pdTRUE) {
    g_state.camMode = CAM_GRAY;
    xSemaphoreGive(stateMux);
  }
  return res;
}

// ── SERVER SETUP ──────────────────────────────────────────────────────────────
static void reg(httpd_handle_t srv, const char* uri, httpd_method_t m, esp_err_t (*h)(httpd_req_t*)) {
  httpd_uri_t u = {};
  u.uri = uri; u.method = m; u.handler = h;
  httpd_register_uri_handler(srv, &u);
}

void startHttpServers() {
  httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
  cfg.server_port = HTTP_PORT_API;
  cfg.max_uri_handlers = 24;
  cfg.uri_match_fn = httpd_uri_match_wildcard;
  cfg.lru_purge_enable = true;
  cfg.stack_size = 8192;

  httpd_handle_t api = NULL;
  if (httpd_start(&api, &cfg) == ESP_OK) {
    reg(api, "/telemetry",         HTTP_GET,  hTelemetry);
    reg(api, "/frame",             HTTP_GET,  hFrame);
    reg(api, "/state/latest",      HTTP_GET,  hStateLatest);
    reg(api, "/history",           HTTP_GET,  hHistory);
    reg(api, "/events",            HTTP_GET,  hEvents);
    reg(api, "/game/start",        HTTP_POST, hGameStart);
    reg(api, "/game/end",          HTTP_POST, hGameEnd);
    reg(api, "/command",           HTTP_POST, hCommand);
    reg(api, "/settings",          HTTP_POST, hSettings);
    reg(api, "/place/target",      HTTP_POST, hPlaceTarget);
    reg(api, "/place/clear",       HTTP_POST, hPlaceClear);
    reg(api, "/mount/recalibrate", HTTP_POST, hRecalibrate);
    reg(api, "/calibrate/start",   HTTP_POST, hCalibStart);
    reg(api, "/calibrate/ball",    HTTP_POST, hCalibBall);
    reg(api, "/calibrate/finish",  HTTP_POST, hCalibFinish);
    reg(api, "/selftest",          HTTP_GET,  hSelfTest);
    reg(api, "/*",                 HTTP_GET,  hStatic);  // wildcard LAST
    Serial.printf("[OK] HTTP API on port %d\n", HTTP_PORT_API);
  }

  httpd_config_t scfg = HTTPD_DEFAULT_CONFIG();
  scfg.server_port = HTTP_PORT_STREAM;
  scfg.max_uri_handlers = 2;
  scfg.stack_size = 8192;
  httpd_handle_t stream = NULL;
  if (httpd_start(&stream, &scfg) == ESP_OK) {
    reg(stream, "/stream", HTTP_GET, hStream);
    Serial.printf("[OK] MJPEG stream on port %d\n", HTTP_PORT_STREAM);
  }
}
