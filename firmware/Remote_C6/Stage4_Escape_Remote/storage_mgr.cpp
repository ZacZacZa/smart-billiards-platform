/*
 * storage_mgr.cpp — LittleFS persistence (badges, scenario, settings)
 * JSON via ArduinoJson v7.
 */
#include "storage_mgr.h"
#include <LittleFS.h>
#include <ArduinoJson.h>

BadgeConfig    g_badges[MAX_BADGES];
uint8_t        g_badgeCount = 0;
EscapeSettings g_settings;

bool storageBegin() {
  if (!LittleFS.begin(true)) {   // formatOnFail
    Serial.println("[ERR] LittleFS mount failed");
    return false;
  }
  return true;
}

// ── SETTINGS ──────────────────────────────────────────────────────────────────
void loadSettings() {
  File f = LittleFS.open(PATH_SETTINGS, "r");
  if (!f) return;
  JsonDocument doc;
  if (deserializeJson(doc, f) == DeserializationError::Ok) {
    g_settings.cameraModeEnabled = doc["cameraModeEnabled"] | true;
  }
  f.close();
}

void saveSettings() {
  File f = LittleFS.open(PATH_SETTINGS, "w");
  if (!f) return;
  JsonDocument doc;
  doc["cameraModeEnabled"] = g_settings.cameraModeEnabled;
  serializeJson(doc, f);
  f.close();
}

// ── BADGES ────────────────────────────────────────────────────────────────────
void badgeUidToString(const BadgeConfig* b, char* out, size_t outLen) {
  out[0] = 0;
  size_t n = 0;
  for (uint8_t i = 0; i < b->uidLen && n + 3 < outLen; i++) {
    n += snprintf(out + n, outLen - n, "%s%02X", i ? ":" : "", b->uid[i]);
  }
}

bool badgeUidFromString(const char* s, uint8_t* uid, uint8_t* uidLen) {
  *uidLen = 0;
  while (*s && *uidLen < 7) {
    char* end;
    long v = strtol(s, &end, 16);
    if (end == s || v < 0 || v > 255) return false;
    uid[(*uidLen)++] = (uint8_t)v;
    s = end;
    if (*s == ':') s++;
    else if (*s) return false;
  }
  return *uidLen > 0;
}

void loadBadges() {
  g_badgeCount = 0;
  File f = LittleFS.open(PATH_BADGES, "r");
  if (!f) return;
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, f);
  f.close();
  if (err != DeserializationError::Ok) return;
  for (JsonObject jb : doc["badges"].as<JsonArray>()) {
    if (g_badgeCount >= MAX_BADGES) break;
    BadgeConfig* b = &g_badges[g_badgeCount];
    memset(b, 0, sizeof(*b));
    const char* uid = jb["uid"] | "";
    if (!badgeUidFromString(uid, b->uid, &b->uidLen)) continue;
    strlcpy(b->name, jb["name"] | "", sizeof(b->name));
    strlcpy(b->text, jb["text"] | "", sizeof(b->text));
    b->r = jb["r"] | 0;
    b->g = jb["g"] | 0;
    b->b = jb["b"] | 0;
    b->useLed = jb["useLed"] | false;
    b->role = jb["role"] | 0;
    g_badgeCount++;
  }
  Serial.printf("[STORE] %u badges loaded\n", g_badgeCount);
}

void saveBadges() {
  File f = LittleFS.open(PATH_BADGES, "w");
  if (!f) return;
  JsonDocument doc;
  JsonArray arr = doc["badges"].to<JsonArray>();
  for (uint8_t i = 0; i < g_badgeCount; i++) {
    BadgeConfig* b = &g_badges[i];
    JsonObject jb = arr.add<JsonObject>();
    char uidStr[24];
    badgeUidToString(b, uidStr, sizeof(uidStr));
    jb["uid"] = uidStr;
    jb["name"] = b->name;
    jb["text"] = b->text;
    jb["r"] = b->r;
    jb["g"] = b->g;
    jb["b"] = b->b;
    jb["useLed"] = b->useLed;
    jb["role"] = b->role;
  }
  serializeJson(doc, f);
  f.close();
}

int badgeFindByUid(const uint8_t* uid, uint8_t uidLen) {
  for (uint8_t i = 0; i < g_badgeCount; i++) {
    if (g_badges[i].uidLen == uidLen && memcmp(g_badges[i].uid, uid, uidLen) == 0) return i;
  }
  return -1;
}

int badgeAdd(const BadgeConfig* b) {
  if (g_badgeCount >= MAX_BADGES) return -1;
  int existing = badgeFindByUid(b->uid, b->uidLen);
  if (existing >= 0) {   // re-register = overwrite
    g_badges[existing] = *b;
    saveBadges();
    return existing;
  }
  g_badges[g_badgeCount] = *b;
  saveBadges();
  return g_badgeCount++;
}

bool badgeDelete(uint8_t idx) {
  if (idx >= g_badgeCount) return false;
  memmove(&g_badges[idx], &g_badges[idx + 1], (g_badgeCount - idx - 1) * sizeof(BadgeConfig));
  g_badgeCount--;
  saveBadges();
  return true;
}

// ── SCENARIO ──────────────────────────────────────────────────────────────────
const char* defaultScenarioJson() {
  return R"JSON({
  "name": "Demo Escape",
  "stages": [
    {"type": "riddle", "judge": "color", "target": "red",
     "text": "I am the color of alarm and ripe fruit. Show me something RED.",
     "hint": "Walk the room. Apples, books, a shirt..."},
    {"type": "riddle", "judge": "object", "target": "red_disc",
     "text": "Round and red like a tiny sun. Show it to the watching eye.",
     "hint": "It rolls off tables."},
    {"type": "riddle", "judge": "object", "target": "blue_block",
     "text": "Four corners, cold and blue. The eye wants the block.",
     "hint": "Not the disc. The other one."},
    {"type": "badge_sequence", "badges": ["Clue_01", "Clue_02", "Clue_03"],
     "text": "Three badges hide in the room. Scan them in order: 1, 2, 3.",
     "hint": "Start where you started."},
    {"type": "digicode", "target": "4815",
     "text": "The three clues spoke of digits. Enter the 4-digit code, then #.",
     "hint": "First digit is even."},
    {"type": "morse_input", "target": "SOS",
     "text": "Signal for help on the side button. Three short, three long, three short.",
     "hint": "dot dot dot, dash dash dash, dot dot dot"}
  ]
})JSON";
}

String scenarioText() {
  File f = LittleFS.open(PATH_SCENARIO, "r");
  if (f) {
    String s = f.readString();
    f.close();
    if (s.length()) return s;
  }
  return String(defaultScenarioJson());
}

bool saveScenarioText(const char* jsonText) {
  File f = LittleFS.open(PATH_SCENARIO, "w");
  if (!f) return false;
  size_t w = f.print(jsonText);
  f.close();
  return w == strlen(jsonText);
}

uint8_t loadScenario(Stage* stages, uint8_t maxStages) {
  String text = scenarioText();
  JsonDocument doc;
  if (deserializeJson(doc, text) != DeserializationError::Ok) {
    Serial.println("[STORE] scenario parse error");
    return 0;
  }
  uint8_t n = 0;
  for (JsonObject js : doc["stages"].as<JsonArray>()) {
    if (n >= maxStages) break;
    Stage* st = &stages[n];
    memset(st, 0, sizeof(*st));
    int t = stageTypeFromName(js["type"] | "");
    if (t < 0) continue;
    st->type = (uint8_t)t;
    const char* judge = js["judge"] | "color";
    st->judge = !strcmp(judge, "object") ? 1 : !strcmp(judge, "imagenet") ? 2 : 0;
    strlcpy(st->text, js["text"] | "", sizeof(st->text));
    strlcpy(st->hint, js["hint"] | "", sizeof(st->hint));
    strlcpy(st->target, js["target"] | "", sizeof(st->target));
    JsonArray items = js["badges"].isNull() ? js["combo"].as<JsonArray>() : js["badges"].as<JsonArray>();
    for (JsonVariant v : items) {
      if (st->itemCount >= STAGE_MAX_ITEMS) break;
      strlcpy(st->items[st->itemCount++], v.as<const char*>() ?: "", STAGE_ITEM_LEN);
    }
    st->param = js["param"] | 0;
    n++;
  }
  Serial.printf("[STORE] scenario: %u stages\n", n);
  return n;
}
