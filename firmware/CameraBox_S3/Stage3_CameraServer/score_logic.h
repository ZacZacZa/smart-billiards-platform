/*
 * score_logic.h — billiards score + undo logic (pure C++, host-testable)
 *
 * Used by espnow_relay.cpp on the Camera Box and by test/host_tests.cpp
 * (compile with g++, no Arduino needed). The Remote keypad sends raw keys;
 * the BOX applies them so scoring works with no phone connected, and the
 * web app just reflects g_state through /telemetry.
 *
 * Key map (Remote keypad):
 *   '1' = P1 +1      '4' = P1 -1
 *   '2' = P2 +1      '5' = P2 -1
 *   'D' = undo the last bump (one level deep)
 *
 * Scores clamp to 0..999. A bump that would clamp is a no-op and clears
 * the undo slot (nothing to undo).
 */
#pragma once
#include <stdint.h>

struct ScoreUndo {
  bool    valid  = false;
  uint8_t player = 0;    // 1 or 2
  int16_t delta  = 0;    // +1 or -1
};

inline bool scoreIsScoreKey(char key) {
  return key == '1' || key == '2' || key == '4' || key == '5' ||
         key == 'D' || key == 'd';
}

// Applies one key to the scores. Returns true when a score actually changed.
inline bool scoreApplyKey(uint16_t* p1, uint16_t* p2, char key, ScoreUndo* undo) {
  if (key == 'D' || key == 'd') {
    if (!undo->valid) return false;
    uint16_t* target = undo->player == 1 ? p1 : p2;
    int32_t v = (int32_t)*target - undo->delta;
    if (v < 0) v = 0;
    if (v > 999) v = 999;
    *target = (uint16_t)v;
    undo->valid = false;
    return true;
  }

  uint8_t player = 0;
  int16_t delta = 0;
  switch (key) {
    case '1': player = 1; delta = +1; break;
    case '2': player = 2; delta = +1; break;
    case '4': player = 1; delta = -1; break;
    case '5': player = 2; delta = -1; break;
    default:  return false;
  }

  uint16_t* target = player == 1 ? p1 : p2;
  int32_t v = (int32_t)*target + delta;
  if (v < 0) v = 0;
  if (v > 999) v = 999;
  if ((int32_t)*target == v) {          // no-op at the bound (e.g. -1 at 0)
    undo->valid = false;
    return false;
  }
  *target = (uint16_t)v;
  undo->valid  = true;
  undo->player = player;
  undo->delta  = delta;
  return true;
}
