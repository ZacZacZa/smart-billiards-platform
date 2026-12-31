/*
 * recognize.h — enrolled-object recognition (escape mode, APP_COMPANION)
 *
 * Same algorithm as the mock (vision/mock_camera_box.py, esc_* functions):
 * baseline diff -> largest blob -> hole fill -> 18-bin hue histogram +
 * 7 Hu moments -> nearest-enrolled-object by combined color/shape distance.
 * KEEP THE CONSTANTS IN SYNC WITH THE MOCK: thresholds tuned in the mock
 * must mean the same thing here.
 *
 * All math runs on a 160x120 (QQVGA) RGB565 frame, plain C, no libraries.
 */
#pragma once
#include <stdint.h>
#include <stdbool.h>

#define ESC_FRAME_W        160
#define ESC_FRAME_H        120
#define ESC_FRAME_PX       (ESC_FRAME_W * ESC_FRAME_H)
#define ESC_RGB565_LEN     (ESC_FRAME_PX * 2)

// ── TUNABLES (mirror ESCAPE{} in vision/mock_camera_box.py) ──────────────────
#define ESC_DIFF_THRESH    25      // gray absdiff per-pixel threshold vs baseline
#define ESC_MIN_BLOB_AREA  250     // px at 160x120
#define ESC_HIST_BINS      18      // hue bins of 10 (OpenCV hue scale 0-179)
#define ESC_SAT_MIN        40      // ignore near-gray pixels in the hue histogram
#define ESC_VAL_MIN        40      // ignore near-black pixels
#define ESC_HIST_WEIGHT    0.6f
#define ESC_HU_WEIGHT      0.4f
#define ESC_HU_REF         1.0f
#define ESC_MATCH_MIN_CONF 0.62f

// ── SIGNATURE ─────────────────────────────────────────────────────────────────
struct EscSignature {
  float    hist[ESC_HIST_BINS];  // normalized (sums to 1; all zero if < 20 colored px)
  float    hu[7];                // raw Hu moments of the filled blob silhouette
  float    aspect;               // bounding box w/h
  float    extent;               // area / (w*h)
  uint16_t area;                 // blob area in px
  int16_t  hue;                  // dominant hue 0-179, -1 if too few colored px
};

// rgb565: ESC_RGB565_LEN bytes. baseGray: ESC_FRAME_PX bytes (luma of the
// empty scene). Returns false when no object blob >= ESC_MIN_BLOB_AREA.
bool escExtractSignature(const uint8_t* rgb565, const uint8_t* baseGray, EscSignature* out);

// Combined color+shape similarity, 0..1 (higher = more alike).
float escScore(const EscSignature* a, const EscSignature* b);

// Dominant-hue -> color name from ESC_COLOR_TABLE ("unknown" if hue < 0).
const char* escColorName(int16_t hue);

// Luma extraction used for the baseline (also exposed for capture helpers).
uint8_t escRgb565Gray(const uint8_t* rgb565, int px);
