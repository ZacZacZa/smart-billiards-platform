/*
 * setup_portal.cpp — SoftAP + WebServer config portal (see header)
 *
 * The single-page UI is plain HTML/JS (no external assets — the hotspot has
 * no internet). All state changes go through small JSON endpoints below.
 */
#include "setup_portal.h"
#include "config.h"
#include "storage_mgr.h"
#include "rfid_scanner.h"
#include "input_mgr.h"
#include "oled_ui.h"
#include "espnow_link.h"
#include "game_engine.h"
#include <WiFi.h>
#include <WebServer.h>
#include <ArduinoJson.h>

static WebServer server(80);
static uint32_t  portalStartMs = 0;

// ── PAGE ──────────────────────────────────────────────────────────────────────
static const char PORTAL_PAGE[] PROGMEM = R"HTML(<!DOCTYPE html><html><head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Escape Remote Setup</title>
<style>
body{font-family:system-ui;background:#082012;color:#e8f0e9;max-width:640px;margin:0 auto;padding:12px}
h1{font-size:18px}h2{font-size:13px;text-transform:uppercase;color:#9db8a4;letter-spacing:1px;margin:16px 0 6px}
.card{background:#0d2818;border:1px solid #1d5c38;border-radius:10px;padding:12px;margin-bottom:12px}
input,select,textarea{background:#082012;color:#e8f0e9;border:1px solid #1d5c38;border-radius:6px;padding:6px 8px;font-size:14px;margin:2px 0}
button{background:#14532d;color:#4ade80;border:1px solid #1d5c38;border-radius:6px;padding:7px 12px;font-size:14px;cursor:pointer;margin:2px}
table{width:100%;border-collapse:collapse;font-size:13px}td,th{padding:4px;border-bottom:1px solid #14442a;text-align:left}
textarea{width:100%;min-height:220px;font-family:monospace;font-size:12px}
.row{display:flex;gap:6px;flex-wrap:wrap;align-items:center}
#msg{color:#facc15;min-height:18px;font-size:13px}
.danger{background:#7f1d1d;color:#fecaca}
</style></head><body>
<h1>🗝 Escape Remote — Setup</h1><div id="msg"></div>

<div class="card"><h2>1 · Scan a badge</h2>
<div class="row"><button onclick="scan()">Read last scanned UID</button><b id="uid">—</b></div>
<small>Hold a badge under the Remote, then click. UID auto-fills the form below.</small></div>

<div class="card"><h2>2 · Register badge</h2>
<div class="row"><input id="b_uid" placeholder="UID (AA:BB:..)" size="16">
<input id="b_name" placeholder="Name (Clue_01)" size="12"></div>
<div class="row"><input id="b_text" placeholder="OLED clue text" size="34"></div>
<div class="row">Ring color: <input type="color" id="b_color" value="#4ade80">
<label><input type="checkbox" id="b_useled" checked> use LED</label>
<select id="b_role"><option value="0">CLUE</option><option value="1">KEYCARD</option>
<option value="2">TRAP</option><option value="3">HINT</option></select>
<button onclick="addBadge()">Save badge</button></div></div>

<div class="card"><h2>Registered badges</h2>
<table id="badges"><tbody></tbody></table></div>

<div class="card"><h2>Scenario deck (JSON)</h2>
<textarea id="scenario"></textarea>
<div class="row"><button onclick="loadScenario()">Reload</button>
<button onclick="saveScenario()">Save to Remote</button></div></div>

<div class="card"><h2>Objects on the Camera Box</h2>
<div class="row"><input id="o_name" placeholder="Object name (brass_key)" size="16">
<button onclick="enroll()">Enroll (hold object to lens)</button></div>
<div id="o_result"></div>
<small>The box watches for the object for 15 s after you click.</small></div>

<div class="card"><h2>Settings</h2>
<label><input type="checkbox" id="cam"> Camera Box mode (ESP-NOW link)</label>
<div class="row"><button onclick="saveSettings()">Save settings</button>
<button class="danger" onclick="resetProgress()">Reset game progress</button>
<button class="danger" onclick="restart()">Restart Remote</button></div></div>

<script>
const $=i=>document.getElementById(i);
const msg=t=>{$('msg').textContent=t;setTimeout(()=>$('msg').textContent='',4000)};
async function j(p,o){const r=await fetch(p,o);return r.json()}
async function scan(){const r=await j('/api/scan');if(r.uid){$('uid').textContent=r.uid;$('b_uid').value=r.uid}else msg('no badge seen yet — hold one under the Remote')}
async function addBadge(){
 const c=$('b_color').value;
 const b={uid:$('b_uid').value,name:$('b_name').value,text:$('b_text').value,
  r:parseInt(c.slice(1,3),16),g:parseInt(c.slice(3,5),16),b:parseInt(c.slice(5,7),16),
  useLed:$('b_useled').checked,role:parseInt($('b_role').value)};
 const r=await j('/api/badges',{method:'POST',body:JSON.stringify(b)});
 msg(r.ok?'badge saved':'error: '+(r.error||'?'));loadBadges()}
async function loadBadges(){
 const r=await j('/api/badges');const tb=$('badges').querySelector('tbody');tb.innerHTML='';
 r.badges.forEach(b=>{const tr=document.createElement('tr');
  tr.innerHTML=`<td>${b.uid}</td><td>${b.name}</td><td>${b.text||''}</td>
   <td style="color:rgb(${b.r},${b.g},${b.b})">⬤</td>
   <td><button class="danger" onclick="delBadge(${b.i})">x</button></td>`;tb.appendChild(tr)})}
async function delBadge(i){await j('/api/badge/delete?i='+i);loadBadges()}
async function loadScenario(){const r=await fetch('/api/scenario');$('scenario').value=await r.text()}
async function saveScenario(){const r=await j('/api/scenario',{method:'POST',body:$('scenario').value});msg(r.ok?'scenario saved':'invalid JSON')}
async function enroll(){
 msg('enrolling… hold the object 20-40 cm from the lens');
 const r=await j('/api/enroll',{method:'POST',body:JSON.stringify({name:$('o_name').value,timeout_ms:15000})});
 $('o_result').textContent=r.ok?`enrolled #${r.id} "${r.name||''}" hue=${r.hue}`:'failed: '+(r.error||r.status)}
async function saveSettings(){const r=await j('/api/settings',{method:'POST',body:JSON.stringify({cameraModeEnabled:$('cam').checked})});msg(r.ok?'saved':'error')}
async function resetProgress(){await j('/api/reset',{method:'POST'});msg('progress reset')}
async function restart(){await j('/api/restart',{method:'POST'});msg('restarting…')}
(async()=>{loadBadges();loadScenario();const s=await j('/api/settings');$('cam').checked=!!s.cameraModeEnabled})();
</script></body></html>)HTML";

// ── HANDLERS ──────────────────────────────────────────────────────────────────
static void sendJson(const String& body, int code = 200) {
  server.send(code, "application/json", body);
}

static void hRoot() {
  server.send_P(200, "text/html", PORTAL_PAGE);
}

static void hScan() {
  uint8_t uid[7], uidLen = 0;
  if (!rfidLastUid(uid, &uidLen)) return sendJson("{}");
  char s[24];
  size_t n = 0;
  for (uint8_t i = 0; i < uidLen && n + 3 < sizeof(s); i++)
    n += snprintf(s + n, sizeof(s) - n, "%s%02X", i ? ":" : "", uid[i]);
  String out = "{\"uid\":\"";
  out += s;
  out += "\"}";
  sendJson(out);
}

static void hBadgesGet() {
  JsonDocument doc;
  JsonArray arr = doc["badges"].to<JsonArray>();
  for (uint8_t i = 0; i < g_badgeCount; i++) {
    BadgeConfig* b = &g_badges[i];
    JsonObject jb = arr.add<JsonObject>();
    char uidStr[24];
    badgeUidToString(b, uidStr, sizeof(uidStr));
    jb["i"] = i;
    jb["uid"] = uidStr;
    jb["name"] = b->name;
    jb["text"] = b->text;
    jb["r"] = b->r;
    jb["g"] = b->g;
    jb["b"] = b->b;
    jb["useLed"] = b->useLed;
    jb["role"] = b->role;
  }
  String out;
  serializeJson(doc, out);
  sendJson(out);
}

static void hBadgesPost() {
  String body = server.arg("plain");
  JsonDocument doc;
  if (deserializeJson(doc, body) != DeserializationError::Ok)
    return sendJson("{\"ok\":false,\"error\":\"bad json\"}", 400);
  BadgeConfig b;
  memset(&b, 0, sizeof(b));
  if (!badgeUidFromString(doc["uid"] | "", b.uid, &b.uidLen))
    return sendJson("{\"ok\":false,\"error\":\"bad uid\"}", 400);
  strlcpy(b.name, doc["name"] | "", sizeof(b.name));
  strlcpy(b.text, doc["text"] | "", sizeof(b.text));
  b.r = doc["r"] | 0;
  b.g = doc["g"] | 0;
  b.b = doc["b"] | 0;
  b.useLed = doc["useLed"] | false;
  b.role = doc["role"] | 0;
  int idx = badgeAdd(&b);
  if (idx < 0) return sendJson("{\"ok\":false,\"error\":\"badge list full (20)\"}", 400);
  String out = "{\"ok\":true,\"i\":";
  out += idx;
  out += "}";
  sendJson(out);
}

static void hBadgeDelete() {
  int i = server.arg("i").toInt();
  sendJson(badgeDelete((uint8_t)i) ? "{\"ok\":true}" : "{\"ok\":false}");
}

static void hScenarioGet() {
  server.send(200, "application/json", scenarioText());
}

static void hScenarioPost() {
  String body = server.arg("plain");
  JsonDocument doc;
  if (deserializeJson(doc, body) != DeserializationError::Ok)
    return sendJson("{\"ok\":false,\"error\":\"invalid JSON\"}", 400);
  sendJson(saveScenarioText(body.c_str()) ? "{\"ok\":true}" : "{\"ok\":false}");
}

static void hSettingsGet() {
  sendJson(g_settings.cameraModeEnabled ? "{\"cameraModeEnabled\":true}" : "{\"cameraModeEnabled\":false}");
}

static void hSettingsPost() {
  JsonDocument doc;
  if (deserializeJson(doc, server.arg("plain")) != DeserializationError::Ok)
    return sendJson("{\"ok\":false}", 400);
  g_settings.cameraModeEnabled = doc["cameraModeEnabled"] | true;
  saveSettings();
  sendJson("{\"ok\":true}");
}

static void hReset() {
  engineResetProgress();
  sendJson("{\"ok\":true}");
}

static void hRestart() {
  sendJson("{\"ok\":true}");
  delay(300);
  ESP.restart();
}

static void hEnroll() {
  JsonDocument doc;
  if (deserializeJson(doc, server.arg("plain")) != DeserializationError::Ok)
    return sendJson("{\"ok\":false,\"error\":\"bad json\"}", 400);
  const char* name = doc["name"] | "";
  uint32_t tmo = doc["timeout_ms"] | 15000;
  if (!name[0]) return sendJson("{\"ok\":false,\"error\":\"name required\"}", 400);
  if (!espnowCamOnline())
    return sendJson("{\"ok\":false,\"error\":\"no camera box link (boot it in COMPANION mode)\"}", 400);
  espnowSendEnrollReq(name, tmo);
  uint32_t deadline = millis() + tmo + 2000;
  EscapePacket res;
  while ((int32_t)(millis() - deadline) < 0) {
    if (espnowPollEnrollResult(&res)) {
      if (res.status == ESC_ENROLL_OK) {
        char out[128];
        snprintf(out, sizeof(out),
                 "{\"ok\":true,\"id\":%u,\"name\":\"%s\",\"hue\":%u,\"area\":%u}",
                 res.id, name, res.hue, res.blobArea);
        return sendJson(out);
      }
      const char* err = res.status == ESC_ENROLL_FULL ? "object DB full" :
                        res.status == ESC_ENROLL_NO_OBJECT ? "no object seen" : "box error";
      String out = "{\"ok\":false,\"status\":";
      out += res.status;
      out += ",\"error\":\"";
      out += err;
      out += "\"}";
      return sendJson(out, 400);
    }
    delay(50);
  }
  sendJson("{\"ok\":false,\"error\":\"box did not answer\"}", 400);
}

// ── OLED ──────────────────────────────────────────────────────────────────────
static void drawPortal() {
  if (!g_oledOk) return;
  oledBeginFrame();
  oledStatusBar("SETUP", -1, -1, espnowCamOnline(), (millis() - portalStartMs) / 1000);
  oledWrappedText("WiFi: " PORTAL_SSID, 23);
  oledWrappedText("open 192.168.4.1", 35);
  oledWrappedText("hold D1 3s = exit", 55);
  oledFlush();
}

// ── PUBLIC ────────────────────────────────────────────────────────────────────
void portalBegin() {
  portalStartMs = millis();
  WiFi.mode(WIFI_AP_STA);   // keep ESP-NOW (STA ch1) alive next to the portal AP
  WiFi.softAP(PORTAL_SSID, PORTAL_PASS, ESPNOW_CHANNEL);
  Serial.printf("[PORTAL] AP %s ip=%s\n", PORTAL_SSID, WiFi.softAPIP().toString().c_str());

  server.on("/", HTTP_GET, hRoot);
  server.on("/api/scan", HTTP_GET, hScan);
  server.on("/api/badges", HTTP_GET, hBadgesGet);
  server.on("/api/badges", HTTP_POST, hBadgesPost);
  server.on("/api/badge/delete", HTTP_GET, hBadgeDelete);
  server.on("/api/scenario", HTTP_GET, hScenarioGet);
  server.on("/api/scenario", HTTP_POST, hScenarioPost);
  server.on("/api/settings", HTTP_GET, hSettingsGet);
  server.on("/api/settings", HTTP_POST, hSettingsPost);
  server.on("/api/reset", HTTP_POST, hReset);
  server.on("/api/enroll", HTTP_POST, hEnroll);
  server.on("/api/restart", HTTP_POST, hRestart);
  server.begin();
  drawPortal();
}

void portalTick() {
  server.handleClient();

  static uint32_t lastDraw = 0;
  if (millis() - lastDraw > 1000) {
    lastDraw = millis();
    drawPortal();
  }

  // hold D1 ~3 s to exit (restart into billiards mode)
  static uint32_t holdSince = 0;
  if (digitalRead(PIN_BTN) == LOW) {
    if (!holdSince) holdSince = millis();
    else if (millis() - holdSince > 3000) ESP.restart();
  } else {
    holdSince = 0;
  }
}
