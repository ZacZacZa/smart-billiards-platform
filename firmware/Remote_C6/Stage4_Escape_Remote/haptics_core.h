/*
 * haptics_core.h — non-blocking haptic pattern scheduler (pure logic)
 *
 * The Arduino glue calls hapticsTick() every loop and applies the returned
 * PWM duty to the motor pin (analogWrite). Patterns preempt the continuous
 * proximity pulse; a pattern never preempts another pattern.
 *
 * Host-compilable: included by test/host_tests.cpp.
 */
#pragma once
#include <stdint.h>
#include <string.h>
#include "morse.h"

// named patterns
enum HapticPattern : uint8_t {
  HP_NONE = 0,
  HP_KEY,        // short tick on keypress
  HP_CLICK,      // safe-cracker tumbler click
  HP_SUCCESS,    // badge found / stage clear
  HP_ERROR,      // wrong input
  HP_TRAP,       // sequence broken
  HP_VICTORY,    // game complete
};

// proximity tiers (from scan_logic hitrateTier)
// 0 = off, 1 = edge of range (soft, slow), 2 = close (fast, strong)

struct Haptics {
  // pattern playback
  uint8_t  pattern;        // active HapticPattern, HP_NONE when idle
  uint8_t  seg;            // current segment index
  uint32_t segEndMs;
  bool     segOn;
  // morse playback
  char     morseWord[MORSE_MAX_WORD + 1];
  uint8_t  morseChar;
  uint8_t  morseSym;
  bool     morseActive;
  // proximity
  uint8_t  proxTier;
  uint32_t proxNextMs;
};

// segment tables: {onMs, offMs, duty} triples, terminated by onMs == 0
struct HapticSeg { uint16_t onMs, offMs; uint8_t duty; };

inline void hapticsInit(Haptics* h) { memset(h, 0, sizeof(*h)); }

inline const HapticSeg* hapticsPatternSegs(uint8_t pattern) {
  static const HapticSeg KEY[]     = {{40, 0, 180}, {0, 0, 0}};
  static const HapticSeg CLICK[]   = {{25, 0, 255}, {0, 0, 0}};
  static const HapticSeg SUCCESS[] = {{90, 60, 220}, {90, 60, 220}, {160, 0, 255}, {0, 0, 0}};
  static const HapticSeg ERROR[]   = {{220, 0, 200}, {0, 0, 0}};
  static const HapticSeg TRAP[]    = {{120, 80, 255}, {120, 80, 255}, {120, 0, 255}, {0, 0, 0}};
  static const HapticSeg VICTORY[] = {{100, 50, 220}, {100, 50, 220}, {100, 50, 220}, {250, 0, 255}, {0, 0, 0}};
  switch (pattern) {
    case HP_KEY:     return KEY;
    case HP_CLICK:   return CLICK;
    case HP_SUCCESS: return SUCCESS;
    case HP_ERROR:   return ERROR;
    case HP_TRAP:    return TRAP;
    case HP_VICTORY: return VICTORY;
    default:         return nullptr;
  }
}

inline void hapticsPlay(Haptics* h, uint8_t pattern, uint32_t nowMs) {
  if (!hapticsPatternSegs(pattern)) return;
  h->pattern = pattern;
  h->seg = 0;
  h->segOn = true;
  h->morseActive = false;
  h->segEndMs = nowMs + hapticsPatternSegs(pattern)[0].onMs;
}

// play a word as haptic Morse (dot 100 ms, dash 300 ms, 100 ms symbol gap,
// 400 ms letter gap). segOn doubles as the morse on/off phase.
inline void hapticsPlayMorse(Haptics* h, const char* word, uint32_t nowMs) {
  strncpy(h->morseWord, word, MORSE_MAX_WORD);
  h->morseWord[MORSE_MAX_WORD] = 0;
  h->morseChar = 0;
  h->morseSym = 0;
  h->morseActive = true;
  h->pattern = HP_NONE;
  h->segOn = false;      // start with the off phase → first symbol starts now
  h->segEndMs = nowMs;
}

inline void hapticsSetProximity(Haptics* h, uint8_t tier) { h->proxTier = tier; }

// returns PWM duty 0-255 for this tick
inline uint8_t hapticsTick(Haptics* h, uint32_t nowMs) {
  // 1. morse playback
  if (h->morseActive) {
    if ((int32_t)(nowMs - h->segEndMs) < 0) return h->segOn ? 220 : 0;
    if (h->segOn) {
      // on-segment done: more symbols in this letter → 100 ms gap, else 400 ms
      h->segOn = false;
      const char* code = morseForChar(h->morseWord[h->morseChar]);
      if (code && code[h->morseSym + 1]) {
        h->morseSym++;
        h->segEndMs = nowMs + 100;
      } else {
        h->morseChar++;
        h->morseSym = 0;
        h->segEndMs = nowMs + 400;
      }
      return 0;
    }
    const char* code = morseForChar(h->morseWord[h->morseChar]);
    if (!code) { h->morseActive = false; return 0; }
    h->segOn = true;
    h->segEndMs = nowMs + (code[h->morseSym] == '.' ? 100 : 300);
    return 220;
  }
  // 2. pattern playback
  if (h->pattern != HP_NONE) {
    const HapticSeg* segs = hapticsPatternSegs(h->pattern);
    if ((int32_t)(nowMs - h->segEndMs) >= 0) {
      if (h->segOn && segs[h->seg].offMs) {   // on → off within the segment
        h->segOn = false;
        h->segEndMs = nowMs + segs[h->seg].offMs;
      } else {                                 // next segment
        h->seg++;
        if (!segs[h->seg].onMs) { h->pattern = HP_NONE; return 0; }
        h->segOn = true;
        h->segEndMs = nowMs + segs[h->seg].onMs;
      }
    }
    if (h->pattern == HP_NONE) return 0;
    return h->segOn ? segs[h->seg].duty : 0;
  }
  // 3. proximity pulse
  if (h->proxTier) {
    if ((int32_t)(nowMs - h->proxNextMs) >= 0) {
      uint32_t period = h->proxTier == 1 ? 700 : 220;   // slow far / fast near
      h->proxNextMs = nowMs + period;
      h->segOn = true;
      h->segEndMs = nowMs + 40;
    }
    if (h->segOn && (int32_t)(nowMs - h->segEndMs) >= 0) h->segOn = false;
    if (h->segOn) return h->proxTier == 1 ? 110 : 200;
  }
  return 0;
}
