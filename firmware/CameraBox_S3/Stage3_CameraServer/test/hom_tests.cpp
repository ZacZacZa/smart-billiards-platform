#include <cstdio>
#include "../homography_logic.h"
static int failures = 0;
#define CHECK(c) do { if(!(c)){ printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while(0)

int main() {
  // camera 160x120 sees the table with a perspective-ish offset:
  // TL(20,15) TR(140,10) BR(145,105) BL(15,100) → table 1930x1000 mm
  float src[8] = {20,15, 140,10, 145,105, 15,100};
  float dst[8] = {0,0, 1930,0, 1930,1000, 0,1000};
  float H[9];
  CHECK(homographyCompute(src, dst, H));
  float X, Y;
  CHECK(homographyMap(H, 20, 15, &X, &Y) && fabsf(X) < 0.5f && fabsf(Y) < 0.5f);
  CHECK(homographyMap(H, 140, 10, &X, &Y) && fabsf(X - 1930) < 0.5f && fabsf(Y) < 0.5f);
  CHECK(homographyMap(H, 145, 105, &X, &Y) && fabsf(X - 1930) < 0.5f && fabsf(Y - 1000) < 0.5f);
  CHECK(homographyMap(H, 15, 100, &X, &Y) && fabsf(X) < 0.5f && fabsf(Y - 1000) < 0.5f);
  // identity mapping
  float srcI[8] = {0,0, 160,0, 160,120, 0,120};
  float dstI[8] = {0,0, 160,0, 160,120, 0,120};
  float HI[9];
  CHECK(homographyCompute(srcI, dstI, HI));
  CHECK(homographyMap(HI, 80, 60, &X, &Y) && fabsf(X - 80) < 0.01f && fabsf(Y - 60) < 0.01f);
  // degenerate (all corners on one line) must fail
  float srcD[8] = {0,0, 10,10, 20,20, 30,30};
  float HD[9];
  CHECK(!homographyCompute(srcD, dstI, HD));
  if (failures) { printf("%d FAILURE(S)\n", failures); return 1; }
  printf("all homography tests passed\n");
  return 0;
}
