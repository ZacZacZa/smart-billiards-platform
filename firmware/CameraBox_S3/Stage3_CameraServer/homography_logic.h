/*
 * homography_logic.h — 4-point homography (pure C++, host-testable)
 *
 * Maps 160x120 camera pixels to table millimeters once the calibration wizard
 * knows the 4 table corners (order: top-left, top-right, bottom-right,
 * bottom-left in the camera view). Used by calibration.cpp (compute + persist)
 * and camera_fsm.cpp (map ball centroids into the state sidecars).
 *
 * DLT with the last row fixed h33 = 1, solved as an 8x8 system by Gaussian
 * elimination with partial pivoting. No libraries; runs anywhere.
 */
#pragma once
#include <stdint.h>
#include <math.h>

// Solve H (3x3, row-major, H[8] = 1) mapping src px → dst mm.
// src/dst are 4 points each, flattened [x0,y0,x1,y1,...].
// Returns false when the corners are degenerate (collinear / duplicated).
inline bool homographyCompute(const float* src, const float* dst, float* H) {
  // Build A h = b for the 8 unknowns h11..h32 (h33 = 1):
  //   [x y 1 0 0 0 -Xx -Xy] h = X
  //   [0 0 0 x y 1 -Yx -Yy] h = Y
  float A[8][9];
  for (int i = 0; i < 4; i++) {
    float x = src[2 * i], y = src[2 * i + 1];
    float X = dst[2 * i], Y = dst[2 * i + 1];
    float r0[9] = {x, y, 1, 0, 0, 0, -X * x, -X * y, X};
    float r1[9] = {0, 0, 0, x, y, 1, -Y * x, -Y * y, Y};
    for (int k = 0; k < 9; k++) { A[2 * i][k] = r0[k]; A[2 * i + 1][k] = r1[k]; }
  }
  // Gaussian elimination with partial pivoting
  for (int col = 0; col < 8; col++) {
    int piv = col;
    for (int r = col + 1; r < 8; r++)
      if (fabsf(A[r][col]) > fabsf(A[piv][col])) piv = r;
    if (fabsf(A[piv][col]) < 1e-7f) return false;   // singular
    if (piv != col)
      for (int k = col; k < 9; k++) { float t = A[col][k]; A[col][k] = A[piv][k]; A[piv][k] = t; }
    for (int r = 0; r < 8; r++) {
      if (r == col) continue;
      float f = A[r][col] / A[col][col];
      for (int k = col; k < 9; k++) A[r][k] -= f * A[col][k];
    }
  }
  for (int i = 0; i < 8; i++) H[i] = A[i][8] / A[i][i];
  H[8] = 1.0f;
  return true;
}

// Map one point. Returns false if the point projects to infinity.
inline bool homographyMap(const float* H, float x, float y, float* X, float* Y) {
  float w = H[6] * x + H[7] * y + H[8];
  if (fabsf(w) < 1e-7f) return false;
  *X = (H[0] * x + H[1] * y + H[2]) / w;
  *Y = (H[3] * x + H[4] * y + H[5]) / w;
  return true;
}
