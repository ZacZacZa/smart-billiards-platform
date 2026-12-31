/*
 * host_tests.cpp — host-side tests for score_logic.h (no Arduino needed)
 *
 * Build + run:
 *   cd firmware/CameraBox_S3/Stage3_CameraServer/test
 *   g++ -std=c++17 -I.. host_tests.cpp -o host_tests && ./host_tests
 *
 * Same pattern as firmware/Remote_C6/Stage4_Escape_Remote/test/.
 */
#include <cstdio>
#include "../score_logic.h"

static int failures = 0;

#define CHECK(cond) do { \
  if (!(cond)) { \
    printf("FAIL line %d: %s\n", __LINE__, #cond); \
    failures++; \
  } \
} while (0)

int main() {
  // key classification
  CHECK(scoreIsScoreKey('1') && scoreIsScoreKey('2'));
  CHECK(scoreIsScoreKey('4') && scoreIsScoreKey('5'));
  CHECK(scoreIsScoreKey('D') && scoreIsScoreKey('d'));
  CHECK(!scoreIsScoreKey('0') && !scoreIsScoreKey('*') && !scoreIsScoreKey('#'));

  uint16_t p1 = 0, p2 = 0;
  ScoreUndo undo;

  // basic bumps
  CHECK(scoreApplyKey(&p1, &p2, '1', &undo) && p1 == 1 && p2 == 0);
  CHECK(scoreApplyKey(&p1, &p2, '2', &undo) && p1 == 1 && p2 == 1);
  CHECK(scoreApplyKey(&p1, &p2, '1', &undo) && p1 == 2);

  // undo reverts the last bump only
  CHECK(undo.valid && undo.player == 1 && undo.delta == 1);
  CHECK(scoreApplyKey(&p1, &p2, 'D', &undo) && p1 == 1);
  CHECK(!undo.valid);
  CHECK(!scoreApplyKey(&p1, &p2, 'D', &undo));   // nothing to undo

  // undo reverts a decrement (adds back)
  p1 = 3; p2 = 2; undo = ScoreUndo{};
  CHECK(scoreApplyKey(&p1, &p2, '5', &undo) && p2 == 1);
  CHECK(scoreApplyKey(&p1, &p2, 'D', &undo) && p2 == 2);

  // clamp at 0: -1 at 0 is a no-op and clears undo
  p1 = 0; p2 = 0; undo = ScoreUndo{};
  CHECK(!scoreApplyKey(&p1, &p2, '4', &undo));
  CHECK(p1 == 0 && !undo.valid);
  CHECK(scoreApplyKey(&p1, &p2, '1', &undo) && p1 == 1);   // still works after

  // clamp at 999
  p1 = 999; undo = ScoreUndo{};
  CHECK(!scoreApplyKey(&p1, &p2, '1', &undo));
  CHECK(p1 == 999 && !undo.valid);

  // unrelated keys are ignored
  p1 = 4; p2 = 5; undo = ScoreUndo{};
  CHECK(!scoreApplyKey(&p1, &p2, '0', &undo));
  CHECK(!scoreApplyKey(&p1, &p2, '*', &undo));
  CHECK(p1 == 4 && p2 == 5);

  // undo of P1 bump must not touch P2
  p1 = 1; p2 = 7; undo = ScoreUndo{};
  CHECK(scoreApplyKey(&p1, &p2, '1', &undo));
  CHECK(scoreApplyKey(&p1, &p2, 'D', &undo) && p1 == 1 && p2 == 7);

  if (failures) {
    printf("\n%d FAILURE(S)\n", failures);
    return 1;
  }
  printf("all score_logic tests passed\n");
  return 0;
}
