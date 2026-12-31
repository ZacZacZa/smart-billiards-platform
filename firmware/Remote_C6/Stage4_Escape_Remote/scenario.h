/*
 * scenario.h — escape scenario model + stage validators (pure logic, no Arduino)
 *
 * A scenario is an ordered list of stages. Stage types:
 *   RIDDLE          show text; camera box judges the object held up
 *   BADGE_SCAN      find any registered badge not yet found
 *   BADGE_SEQUENCE  scan the listed badges in exact order
 *   DIGICODE        enter a PIN on the keypad (# submit, * clear)
 *   MORSE_INPUT     tap a word in Morse on the D1 button
 *   MORSE_OUTPUT    feel a word as haptic Morse, press D1 to continue
 *   SAFE_CRACKER    enter combo digits; haptic CLICK on each right tumbler
 *   PRECISION_HOLD  hold D1 for param ms ± 300 (blind, no visible timer)
 *
 * Host-compilable: included by test/host_tests.cpp.
 */
#pragma once
#include <stdint.h>
#include <string.h>

#define STAGE_MAX_TEXT   96
#define STAGE_MAX_HINT   64
#define STAGE_MAX_TARGET 24
#define STAGE_MAX_ITEMS  4
#define STAGE_ITEM_LEN   16
#define SCENARIO_MAX_STAGES 12

enum StageType : uint8_t {
  STAGE_RIDDLE = 0,
  STAGE_BADGE_SCAN,
  STAGE_BADGE_SEQUENCE,
  STAGE_DIGICODE,
  STAGE_MORSE_INPUT,
  STAGE_MORSE_OUTPUT,
  STAGE_SAFE_CRACKER,
  STAGE_PRECISION_HOLD,
};

struct Stage {
  uint8_t  type;                          // StageType
  uint8_t  judge;                         // riddle only: EscJudge (0 color, 1 object, 2 imagenet)
  char     text[STAGE_MAX_TEXT];          // OLED riddle / instruction
  char     hint[STAGE_MAX_HINT];          // shown after repeated failures
  char     target[STAGE_MAX_TARGET];      // riddle target / digicode PIN / morse word
  char     items[STAGE_MAX_ITEMS][STAGE_ITEM_LEN];  // badge sequence / safe combo digits
  uint8_t  itemCount;
  uint32_t param;                         // precision hold: target ms
};

// ── VALIDATORS (pure) ─────────────────────────────────────────────────────────

inline bool digicodeCheck(const char* expected, const char* entered) {
  return strcmp(expected, entered) == 0;
}

// badge sequence: 1 = correct next badge (advance), 0 = wrong (reset to start),
// 2 = sequence complete
inline uint8_t sequenceStep(const Stage* s, uint8_t pos, const char* scannedName) {
  if (pos >= s->itemCount) return 2;
  if (strncmp(s->items[pos], scannedName, STAGE_ITEM_LEN) == 0) {
    return (pos + 1 >= s->itemCount) ? 2 : 1;
  }
  return 0;
}

// safe cracker: digit == combo[pos] ? (last ? 2 : 1) : 0
inline uint8_t safeCrackerStep(const Stage* s, uint8_t pos, uint8_t digit) {
  if (pos >= s->itemCount) return 2;
  uint8_t want = (uint8_t)(s->items[pos][0] - '0');
  if (want == digit) return (pos + 1 >= s->itemCount) ? 2 : 1;
  return 0;
}

inline bool precisionHoldJudge(uint32_t heldMs, uint32_t targetMs, uint32_t tolMs) {
  uint32_t lo = targetMs > tolMs ? targetMs - tolMs : 0;
  uint32_t hi = targetMs + tolMs;
  return heldMs >= lo && heldMs <= hi;
}

inline bool morseWordCheck(const char* expected, const char* decoded) {
  return strcasecmp(expected, decoded) == 0;
}

// stage type from JSON text ("riddle", "digicode", ...); -1 unknown
inline int stageTypeFromName(const char* name) {
  if (!strcmp(name, "riddle"))         return STAGE_RIDDLE;
  if (!strcmp(name, "badge_scan"))     return STAGE_BADGE_SCAN;
  if (!strcmp(name, "badge_sequence")) return STAGE_BADGE_SEQUENCE;
  if (!strcmp(name, "digicode"))       return STAGE_DIGICODE;
  if (!strcmp(name, "morse_input"))    return STAGE_MORSE_INPUT;
  if (!strcmp(name, "morse_output"))   return STAGE_MORSE_OUTPUT;
  if (!strcmp(name, "safe_cracker"))   return STAGE_SAFE_CRACKER;
  if (!strcmp(name, "precision_hold")) return STAGE_PRECISION_HOLD;
  return -1;
}
