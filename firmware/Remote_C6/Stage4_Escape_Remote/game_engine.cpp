/*
 * game_engine.cpp — escape scenario walker + billiards passthrough + mode select
 */
#include "game_engine.h"
#include "config.h"
#include "storage_mgr.h"
#include "rfid_scanner.h"
#include "input_mgr.h"
#include "oled_ui.h"
#include "espnow_link.h"
#include "haptics_core.h"
#include "morse.h"

// ── STATE ─────────────────────────────────────────────────────────────────────
enum EscPhase : uint8_t {
  PH_INTRO,          // stage text just displayed; arms whatever the stage needs
  PH_RIDDLE_WAIT,    // ESC_VERIFY_REQ in flight
  PH_BADGE_WAIT,     // badge_scan or badge_sequence
  PH_DIGICODE,
  PH_MORSE_IN,
  PH_MORSE_OUT,
  PH_SAFE,
  PH_HOLD,
  PH_VICTORY,
};

static EngineMode g_mode = ENG_BILLIARDS;
static EscPhase   g_phase = PH_INTRO;

static Stage      g_stages[SCENARIO_MAX_STAGES];
static uint8_t    g_stageCount = 0;
static uint8_t    g_stageIdx = 0;
static uint32_t   g_foundMask = 0;
static uint32_t   g_escapeStartMs = 0;

static Haptics    g_haptics;

// per-stage working state
static char     g_pinBuf[PIN_MAX_LEN + 1];
static uint8_t  g_seqPos = 0;
static uint8_t  g_failCount = 0;
static uint8_t  g_riddleId = 0;
static uint32_t g_verifySentMs = 0;
static bool     g_verifyArmed = false;
static char     g_statusMsg[64] = "";

// mode-select key tracking (billiards mode)
static char     g_recentKeys[8] = "";
static bool     g_starArmed = false;

// OLED redraw pacing
static uint32_t g_lastDrawMs = 0;
static bool     g_drawDirty = true;

// ── SMALL HELPERS ─────────────────────────────────────────────────────────────
static void dirty() { g_drawDirty = true; }

static uint32_t escapeElapsed() {
  return g_escapeStartMs ? (millis() - g_escapeStartMs) / 1000 : 0;
}

static void applyHaptics() {
  analogWrite(PIN_VIBRATOR, hapticsTick(&g_haptics, millis()));
}

static void stageClear() {
  hapticsPlay(&g_haptics, HP_SUCCESS, millis());
  g_failCount = 0;
  g_statusMsg[0] = 0;
  if (g_stageIdx + 1 >= g_stageCount) {
    g_phase = PH_VICTORY;
    hapticsPlay(&g_haptics, HP_VICTORY, millis());
    espnowSendRingCmd(ESC_RING_RAINBOW, 0, 0, 0);
  } else {
    g_stageIdx++;
    g_phase = PH_INTRO;
  }
  dirty();
}

static void stageFail(const char* msg) {
  hapticsPlay(&g_haptics, HP_ERROR, millis());
  g_failCount++;
  strlcpy(g_statusMsg, msg, sizeof(g_statusMsg));
  dirty();
}

static void armVerify() {
  Stage* st = &g_stages[g_stageIdx];
  if (!g_settings.cameraModeEnabled || !espnowCamOnline()) {
    g_verifyArmed = false;   // OLED shows the D1 bypass
    return;
  }
  g_riddleId++;
  espnowSendVerifyReq(g_riddleId, st->judge, st->target, 30000);
  g_verifySentMs = millis();
  g_verifyArmed = true;
}

// ── PHASE ENTER ───────────────────────────────────────────────────────────────
static void enterIntro() {
  Stage* st = &g_stages[g_stageIdx];
  g_seqPos = 0;
  g_pinBuf[0] = 0;
  morseReset(inputMorse());
  hapticsSetProximity(&g_haptics, 0);

  switch (st->type) {
    case STAGE_RIDDLE:
      g_phase = PH_RIDDLE_WAIT;
      armVerify();
      break;
    case STAGE_BADGE_SCAN:
    case STAGE_BADGE_SEQUENCE:
      g_phase = PH_BADGE_WAIT;
      break;
    case STAGE_DIGICODE:
      g_phase = PH_DIGICODE;
      break;
    case STAGE_MORSE_INPUT:
      g_phase = PH_MORSE_IN;
      break;
    case STAGE_MORSE_OUTPUT:
      g_phase = PH_MORSE_OUT;
      hapticsPlayMorse(&g_haptics, st->target, millis());
      break;
    case STAGE_SAFE_CRACKER:
      g_phase = PH_SAFE;
      break;
    case STAGE_PRECISION_HOLD:
      g_phase = PH_HOLD;
      break;
    default:
      stageClear();   // unknown type: skip
      break;
  }
  dirty();
}

// ── PHASE TICKS ───────────────────────────────────────────────────────────────
static void tickRiddleWait() {
  Stage* st = &g_stages[g_stageIdx];
  EscapePacket res;

  if (g_verifyArmed && espnowPollVerifyResult(&res)) {
    if (res.id != g_riddleId) return;   // stale result, ignore
    g_verifyArmed = false;
    if (res.status == ESC_VSTATUS_MATCH) {
      stageClear();
    } else if (res.status == ESC_VSTATUS_NO_MATCH) {
      if (res.text[0]) {
        snprintf(g_statusMsg, sizeof(g_statusMsg), "Not that: %s", res.text);
      } else {
        strlcpy(g_statusMsg, "That's not it. Try again.", sizeof(g_statusMsg));
      }
      stageFail(g_statusMsg);
      armVerify();   // re-arm for another try
    } else if (res.status == ESC_VSTATUS_TIMEOUT) {
      stageFail("The eye saw nothing. Try again.");
      armVerify();
    } else {
      stageFail("Camera error. D1 = GM bypass.");
    }
    return;
  }
  // re-arm if the box never answered (link hiccup)
  if (g_verifyArmed && millis() - g_verifySentMs > 36000) {
    g_verifyArmed = false;
    armVerify();
  }
  // GM bypass: long knowledge, short press
  if (inputBtnPressed()) {
    Serial.println("[GAME] riddle GM bypass");
    stageClear();
  }
}

static void tickBadgeWait() {
  Stage* st = &g_stages[g_stageIdx];
  hapticsSetProximity(&g_haptics, rfidProximityTier());

  uint8_t uid[7], uidLen = 0;
  if (!rfidPollLockIn(uid, &uidLen)) return;
  hapticsSetProximity(&g_haptics, 0);

  int bi = badgeFindByUid(uid, uidLen);
  if (bi < 0) {
    stageFail("Unknown badge.");
    return;
  }
  BadgeConfig* b = &g_badges[bi];
  espnowSendBadgeEvent(uid, uidLen, b->r, b->g, b->b, b->useLed, 0);

  if (st->type == STAGE_BADGE_SCAN) {
    if (g_foundMask & (1UL << bi)) {
      stageFail("Already found that one.");
      return;
    }
    g_foundMask |= (1UL << bi);
    strlcpy(g_statusMsg, b->text, sizeof(g_statusMsg));   // clue text on scan
    stageClear();
    strlcpy(g_statusMsg, b->text, sizeof(g_statusMsg));   // survives stageClear
  } else {   // STAGE_BADGE_SEQUENCE
    uint8_t r = sequenceStep(st, g_seqPos, b->name);
    if (r == 2)      stageClear();
    else if (r == 1) { g_seqPos++; hapticsPlay(&g_haptics, HP_CLICK, millis()); dirty(); }
    else             { g_seqPos = 0; hapticsPlay(&g_haptics, HP_TRAP, millis());
                       strlcpy(g_statusMsg, "Wrong order! Start over.", sizeof(g_statusMsg)); dirty(); }
  }
}

static void tickDigicode() {
  Stage* st = &g_stages[g_stageIdx];
  char k = inputGetKey();
  if (!k) return;
  hapticsPlay(&g_haptics, HP_KEY, millis());
  size_t len = strlen(g_pinBuf);
  if (k == '*') {
    g_pinBuf[0] = 0;
  } else if (k == '#') {
    if (digicodeCheck(st->target, g_pinBuf)) stageClear();
    else { stageFail("Wrong code."); g_pinBuf[0] = 0; }
  } else if (isdigit(k) && len < PIN_MAX_LEN) {
    g_pinBuf[len] = k;
    g_pinBuf[len + 1] = 0;
  }
  dirty();
}

static void tickMorseIn() {
  Stage* st = &g_stages[g_stageIdx];
  MorseDecoder* m = inputMorse();
  if (m->wordLen >= strlen(st->target) && st->target[0]) {
    if (morseWordCheck(st->target, m->word)) stageClear();
    else { stageFail("Not the right signal."); morseReset(m); }
    dirty();
  }
  if (inputBtnPressed()) dirty();   // redraw the live pattern
}

static void tickMorseOut() {
  if (inputBtnPressed()) stageClear();
}

static void tickSafe() {
  Stage* st = &g_stages[g_stageIdx];
  char k = inputGetKey();
  if (!k || !isdigit(k)) return;
  uint8_t r = safeCrackerStep(st, g_seqPos, (uint8_t)(k - '0'));
  if (r == 2)      stageClear();
  else if (r == 1) { g_seqPos++; hapticsPlay(&g_haptics, HP_CLICK, millis()); }
  else             { g_seqPos = 0; hapticsPlay(&g_haptics, HP_ERROR, millis());
                     strlcpy(g_statusMsg, "Tumbler slipped. Again.", sizeof(g_statusMsg)); }
  dirty();
}

static void tickHold() {
  Stage* st = &g_stages[g_stageIdx];
  uint32_t held = inputBtnReleased();
  if (!held) return;
  uint32_t target = st->param ? st->param : 5000;
  if (precisionHoldJudge(held, target, 300)) stageClear();
  else {
    char msg[48];
    snprintf(msg, sizeof(msg), "Held %lu.%lus. Feel it again.",
             (unsigned long)(held / 1000), (unsigned long)((held % 1000) / 100));
    stageFail(msg);
  }
  dirty();
}

static void tickVictory() {
  if (inputBtnPressed()) {
    g_mode = ENG_BILLIARDS;
    espnowSendRingCmd(ESC_RING_OFF, 0, 0, 0);
    dirty();
  }
}

// ── MODE SELECT (billiards passthrough) ───────────────────────────────────────
static void tickBilliards() {
  char k = inputGetKey();
  if (!k) return;
  hapticsPlay(&g_haptics, HP_KEY, millis());

  // track recent keys for the *#99 admin code
  size_t n = strlen(g_recentKeys);
  if (n >= sizeof(g_recentKeys) - 1) {
    memmove(g_recentKeys, g_recentKeys + 1, n - 1);
    n--;
  }
  g_recentKeys[n] = k;
  g_recentKeys[n + 1] = 0;
  if (strcmp(g_recentKeys + (n >= 3 ? n - 3 : 0), ADMIN_CODE_SETUP) == 0) {
    engineEnterSetup();
    return;
  }

  if (g_starArmed) {
    g_starArmed = false;
    if (k == MODE_KEY_ESCAPE) engineEnterEscape();
    // other digits: future modes (*2-*6 live on the box/other sketches)
  } else if (k == '*') {
    g_starArmed = true;
  }
  dirty();
}

// ── OLED ──────────────────────────────────────────────────────────────────────
static void drawEscape() {
  Stage* st = g_stageIdx < g_stageCount ? &g_stages[g_stageIdx] : nullptr;
  oledBeginFrame();
  oledStatusBar("ESC", g_stageIdx, g_stageCount, espnowCamOnline(), escapeElapsed());

  if (g_phase == PH_VICTORY) {
    oledCenterLine(30, "ROOM CLEARED!");
    oledCenterLine(44, "You escaped.");
    oledCenterLine(58, "D1 = exit");
    oledFlush();
    return;
  }
  if (!st) { oledFlush(); return; }

  uint8_t lines = oledWrappedText(st->text, 23, 3);
  uint8_t y = 23 + lines * 10 + 2;

  switch (g_phase) {
    case PH_RIDDLE_WAIT:
      if (g_verifyArmed) oledInputEcho(y, ">", "show it to the camera");
      else               oledInputEcho(y, ">", g_settings.cameraModeEnabled ? "no cam link - D1 bypass" : "camera off - D1 bypass");
      break;
    case PH_BADGE_WAIT:
      if (st->type == STAGE_BADGE_SEQUENCE) {
        char prog[20];
        snprintf(prog, sizeof(prog), "badge %u/%u", g_seqPos + 1, st->itemCount);
        oledInputEcho(45, ">", prog);   // fixed row; proximity bar sits at y 55
      } else {
        oledInputEcho(45, ">", "scan a hidden badge");
      }
      oledProximityBar(rfidProximityTier());
      break;
    case PH_DIGICODE:
      oledInputEcho(y, "PIN:", g_pinBuf);
      break;
    case PH_MORSE_IN: {
      char echo[24];
      snprintf(echo, sizeof(echo), "%s [%s]", inputMorse()->word, inputMorse()->pattern);
      oledInputEcho(y, ">", echo);
      break;
    }
    case PH_MORSE_OUT:
      oledInputEcho(y, ">", "feel the buzz... D1 when done");
      break;
    case PH_SAFE: {
      char prog[20];
      snprintf(prog, sizeof(prog), "tumbler %u/%u", g_seqPos + 1, st->itemCount);
      oledInputEcho(y, ">", prog);
      break;
    }
    case PH_HOLD:
      oledInputEcho(y, ">", "hold D1... (no timer!)");
      break;
    default:
      break;
  }

  // status / hint line (small font at the bottom, ~25 chars)
  if (g_statusMsg[0]) {
    oledSmallLine(63, g_statusMsg);
  } else if (g_failCount >= 2 && st->hint[0]) {
    oledSmallLine(63, st->hint);
  }
  oledFlush();
}

static void drawBilliards() {
  oledBeginFrame();
  oledStatusBar("REM", -1, -1, espnowCamOnline(), millis() / 1000);
  oledWrappedText("Smart Billiards remote.", 23);
  oledWrappedText("*1 escape  *#99 setup", 45);
  oledFlush();
}

// ── PUBLIC ────────────────────────────────────────────────────────────────────
void engineBegin(EngineMode mode) {
  hapticsInit(&g_haptics);
  g_stageCount = loadScenario(g_stages, SCENARIO_MAX_STAGES);
  g_stageIdx = 0;
  g_foundMask = 0;
  g_mode = mode;
  g_phase = PH_INTRO;
  dirty();
}

void engineEnterEscape() {
  g_mode = ENG_ESCAPE;
  g_stageIdx = 0;
  g_foundMask = 0;
  g_escapeStartMs = millis();
  g_phase = PH_INTRO;
  hapticsPlay(&g_haptics, HP_SUCCESS, millis());
  dirty();
}

void engineEnterSetup() {
  g_mode = ENG_SETUP;   // the .ino runs the portal loop from here
  dirty();
}

void engineResetProgress() {
  g_stageIdx = 0;
  g_foundMask = 0;
  g_phase = PH_INTRO;
  dirty();
}

EngineMode engineMode()        { return g_mode; }
uint8_t    engineStageIndex()  { return g_stageIdx; }
uint8_t    engineStageCount()  { return g_stageCount; }
uint32_t   engineFoundMask()   { return g_foundMask; }

void engineTick() {
  uint32_t now = millis();

  if (g_mode == ENG_BILLIARDS) tickBilliards();
  else if (g_mode == ENG_ESCAPE) {
    if (g_phase == PH_INTRO) enterIntro();
    else switch (g_phase) {
      case PH_RIDDLE_WAIT: tickRiddleWait(); break;
      case PH_BADGE_WAIT:  tickBadgeWait();  break;
      case PH_DIGICODE:    tickDigicode();   break;
      case PH_MORSE_IN:    tickMorseIn();    break;
      case PH_MORSE_OUT:   tickMorseOut();   break;
      case PH_SAFE:        tickSafe();       break;
      case PH_HOLD:        tickHold();       break;
      case PH_VICTORY:     tickVictory();    break;
      default: break;
    }
  }

  applyHaptics();

  if (g_drawDirty || now - g_lastDrawMs > 500) {
    g_lastDrawMs = now;
    g_drawDirty = false;
    if (g_mode == ENG_ESCAPE) drawEscape();
    else if (g_mode == ENG_BILLIARDS) drawBilliards();
    // ENG_SETUP draws its own screen in setup_portal
  }
}
