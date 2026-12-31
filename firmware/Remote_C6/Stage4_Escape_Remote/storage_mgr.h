/*
 * storage_mgr.h — badge registry + scenario deck + settings in LittleFS
 *
 * Badges: /badges.json  (up to MAX_BADGES entries, survives power-off)
 * Scenario: /scenario.json (game deck; falls back to the compiled-in default)
 * Settings: /settings.json (cameraModeEnabled)
 */
#pragma once
#include <Arduino.h>
#include "config.h"
#include "scenario.h"

enum BadgeRole : uint8_t { ROLE_CLUE = 0, ROLE_KEYCARD, ROLE_TRAP, ROLE_HINT };

struct BadgeConfig {
  uint8_t uid[7];
  uint8_t uidLen;
  char    name[16];
  char    text[64];     // OLED text shown on scan
  uint8_t r, g, b;      // Camera Box ring color
  bool    useLed;
  uint8_t role;         // BadgeRole
};

struct EscapeSettings {
  bool cameraModeEnabled = true;
};

extern BadgeConfig    g_badges[MAX_BADGES];
extern uint8_t        g_badgeCount;
extern EscapeSettings g_settings;

bool storageBegin();                       // mount LittleFS (formats if needed)
void loadSettings();
void saveSettings();
void loadBadges();
void saveBadges();
int  badgeFindByUid(const uint8_t* uid, uint8_t uidLen);   // index or -1
int  badgeAdd(const BadgeConfig* b);                       // index or -1 if full
bool badgeDelete(uint8_t idx);
void badgeUidToString(const BadgeConfig* b, char* out, size_t outLen);  // "AA:BB:.."
bool badgeUidFromString(const char* s, uint8_t* uid, uint8_t* uidLen);

// scenario deck: fills `stages`, returns count (0 on parse error)
uint8_t loadScenario(Stage* stages, uint8_t maxStages);
bool    saveScenarioText(const char* jsonText);
String  scenarioText();                    // raw file (or default) for the portal
const char* defaultScenarioJson();
