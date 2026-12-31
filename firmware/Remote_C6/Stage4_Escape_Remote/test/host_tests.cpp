/*
 * host_tests.cpp — logic tests for the Stage 4 Escape Remote, no Arduino needed
 *
 * Build & run (macOS, from this directory):
 *   g++ -std=c++17 -I.. host_tests.cpp ../morse.cpp -o host_tests && ./host_tests
 *
 * Covers the pure modules: morse, scan_logic (hit-rate + lock-in),
 * scenario validators, haptics_core pattern scheduler + Morse player.
 */
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include "morse.h"
#include "scan_logic.h"
#include "scenario.h"
#include "haptics_core.h"

static int failures = 0;
static int checks = 0;

#define CHECK(cond, msg) do { \
  checks++; \
  if (!(cond)) { failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); } \
} while (0)

// ── morse ─────────────────────────────────────────────────────────────────────
static void testMorse() {
  CHECK(strcmp(morseForChar('S'), "...") == 0, "S = ...");
  CHECK(strcmp(morseForChar('O'), "---") == 0, "O = ---");
  CHECK(strcmp(morseForChar('s'), "...") == 0, "lowercase maps to upper");
  CHECK(morseToChar("...") == 'S', "... = S");
  CHECK(morseToChar("---") == 'O', "--- = O");
  CHECK(morseToChar("-----") == '0', "----- = 0");
  CHECK(morseToChar("x") == 0, "invalid pattern = 0");

  // decoder: tap SOS (dot<300, dash>=300, letter gap handled by endLetter)
  MorseDecoder d;
  morseReset(&d);
  for (int i = 0; i < 3; i++) morsePress(&d, 120, 300);   // S
  CHECK(morseEndLetter(&d) == 'S', "decode S");
  for (int i = 0; i < 3; i++) morsePress(&d, 400, 300);   // O
  CHECK(morseEndLetter(&d) == 'O', "decode O");
  for (int i = 0; i < 3; i++) morsePress(&d, 120, 300);   // S
  CHECK(morseEndLetter(&d) == 'S', "decode S2");
  CHECK(strcmp(d.word, "SOS") == 0, "word = SOS");

  // round trip every letter/digit
  for (char c = 'A'; c <= 'Z'; c++)
    CHECK(morseToChar(morseForChar(c)) == c, "round trip letter");
  for (char c = '0'; c <= '9'; c++)
    CHECK(morseToChar(morseForChar(c)) == c, "round trip digit");
}

// ── hit rate ──────────────────────────────────────────────────────────────────
static void testHitRate() {
  HitRate h;
  hitrateInit(&h, 1000);
  CHECK(hitrateCount(&h, 500) == 0, "empty window = 0");
  hitrateAdd(&h, 100);
  hitrateAdd(&h, 200);
  CHECK(hitrateCount(&h, 1000) == 2, "2 hits in window");
  CHECK(hitrateCount(&h, 1201) == 0, "hits expire after window");
  CHECK(hitrateTier(&h, 300) == 1, "2 hits/s = edge tier");
  hitrateAdd(&h, 250);
  hitrateAdd(&h, 260);
  CHECK(hitrateTier(&h, 300) == 2, "4 hits/s = close tier");
  // sentinel: fresh counter at t=0 must not count empty slots
  HitRate h2;
  hitrateInit(&h2, 1000);
  CHECK(hitrateCount(&h2, 10) == 0, "sentinel slots never count");
}

// ── lock-in ───────────────────────────────────────────────────────────────────
static void testLockIn() {
  RfidLockIn l;
  lockinReset(&l);
  uint8_t uid[4] = {0xDE, 0xAD, 0xBE, 0xEF};
  CHECK(!lockinUpdate(&l, uid, 4, 1000, 900), "first read starts tracking");
  CHECK(!lockinUpdate(&l, uid, 4, 1500, 900), "500 ms is not locked");
  CHECK(lockinUpdate(&l, uid, 4, 1901, 900), "900 ms hold locks in");
  // a gap breaks the streak
  lockinReset(&l);
  lockinUpdate(&l, uid, 4, 1000, 900);
  lockinUpdate(&l, nullptr, 0, 1200, 900);   // card left
  CHECK(!lockinUpdate(&l, uid, 4, 2000, 900), "streak broken by gap restarts");
  // different UID restarts the timer
  lockinReset(&l);
  uint8_t other[4] = {1, 2, 3, 4};
  lockinUpdate(&l, uid, 4, 1000, 900);
  lockinUpdate(&l, other, 4, 1500, 900);
  CHECK(!lockinUpdate(&l, other, 4, 1800, 900), "UID switch restarts timer");
}

// ── scenario validators ───────────────────────────────────────────────────────
static Stage mkSequence() {
  Stage s = {};
  s.type = STAGE_BADGE_SEQUENCE;
  strcpy(s.items[0], "Clue_01");
  strcpy(s.items[1], "Clue_02");
  strcpy(s.items[2], "Clue_03");
  s.itemCount = 3;
  return s;
}

static void testScenario() {
  CHECK(digicodeCheck("4815", "4815"), "digicode right");
  CHECK(!digicodeCheck("4815", "4816"), "digicode wrong");

  Stage s = mkSequence();
  CHECK(sequenceStep(&s, 0, "Clue_01") == 1, "seq first advances");
  CHECK(sequenceStep(&s, 1, "Clue_02") == 1, "seq second advances");
  CHECK(sequenceStep(&s, 2, "Clue_03") == 2, "seq third completes");
  CHECK(sequenceStep(&s, 0, "Clue_02") == 0, "seq wrong order fails");

  Stage c = {};
  c.type = STAGE_SAFE_CRACKER;
  strcpy(c.items[0], "3");
  strcpy(c.items[1], "7");
  strcpy(c.items[2], "1");
  c.itemCount = 3;
  CHECK(safeCrackerStep(&c, 0, 3) == 1, "safe first tumbler");
  CHECK(safeCrackerStep(&c, 1, 7) == 1, "safe second tumbler");
  CHECK(safeCrackerStep(&c, 2, 1) == 2, "safe third opens");
  CHECK(safeCrackerStep(&c, 0, 4) == 0, "safe wrong digit");

  CHECK(precisionHoldJudge(5000, 5000, 300), "hold exact");
  CHECK(precisionHoldJudge(4701, 5000, 300), "hold lower edge");
  CHECK(precisionHoldJudge(5299, 5000, 300), "hold upper edge");
  CHECK(!precisionHoldJudge(4600, 5000, 300), "hold too short");
  CHECK(!precisionHoldJudge(5400, 5000, 300), "hold too long");

  CHECK(morseWordCheck("SOS", "sos") == true, "morse word case-insensitive");
  CHECK(stageTypeFromName("riddle") == STAGE_RIDDLE, "stage type riddle");
  CHECK(stageTypeFromName("safe_cracker") == STAGE_SAFE_CRACKER, "stage type safe");
  CHECK(stageTypeFromName("nope") == -1, "stage type unknown");
}

// ── haptics pattern scheduler ─────────────────────────────────────────────────
static void testHaptics() {
  Haptics h;
  hapticsInit(&h);
  CHECK(hapticsTick(&h, 0) == 0, "idle = 0");

  // SUCCESS pattern: on 90@220, off 60, on 90@220, off 60, on 160@255
  hapticsPlay(&h, HP_SUCCESS, 1000);
  CHECK(hapticsTick(&h, 1000) == 220, "success seg0 on");
  CHECK(hapticsTick(&h, 1089) == 220, "still on at 89 ms");
  CHECK(hapticsTick(&h, 1091) == 0,   "off phase");
  CHECK(hapticsTick(&h, 1151) == 220, "second on");
  CHECK(hapticsTick(&h, 1241) == 0,   "second off");
  CHECK(hapticsTick(&h, 1301) == 255, "final long on");
  CHECK(hapticsTick(&h, 1461) == 0,   "pattern done");

  // proximity pulse: tier 2 = fast strong ticks
  hapticsInit(&h);
  hapticsSetProximity(&h, 2);
  uint8_t d1 = hapticsTick(&h, 2000);
  CHECK(d1 == 200, "proximity tier2 duty");
  CHECK(hapticsTick(&h, 2041) == 0, "proximity tick ends");
  // pattern preempts proximity
  hapticsPlay(&h, HP_CLICK, 2050);
  CHECK(hapticsTick(&h, 2050) == 255, "pattern preempts proximity");

  // morse playback: "S" = dot dot dot
  hapticsInit(&h);
  hapticsPlayMorse(&h, "S", 3000);
  uint32_t t = 3000;
  int onBursts = 0;
  bool wasOn = false;
  for (t = 3000; t < 4000; t += 10) {
    uint8_t duty = hapticsTick(&h, t);
    bool on = duty > 0;
    if (on && !wasOn) onBursts++;
    wasOn = on;
  }
  CHECK(onBursts == 3, "S plays 3 bursts");
  CHECK(h.morseActive == false, "morse done after word");
}

int main() {
  testMorse();
  testHitRate();
  testLockIn();
  testScenario();
  testHaptics();
  printf("%d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}
