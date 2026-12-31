/*
 * balltrack.cpp — per-ball detection at capture time (billiards mode)
 *
 * Runs once per settled state, right after the JPEG is saved: diffs an RGB565
 * QQVGA frame against the stored empty-table color baseline (chroma diff, the
 * same lesson as the escape recognition: colored balls on colored cloth can
 * be luma-identical), labels blobs, filters to ball-sized filled circles, and
 * classifies color against the calibration ball samples.
 *
 * Output feeds the state sidecar (/shots/<game>/state_XXXX.json) so the web
 * app can overlay ball positions and render a top-down table view.
 *
 * Merged blobs (touching balls) are reported as one entry with count>1 —
 * per-ball splitting is future work.
 */
#include <Arduino.h>
#include "shared.h"
#include "homography_logic.h"

#define BT_DIFF_THRESH   25     // max per-channel absdiff vs baseline
#define BT_MAX_BALLS     24

// per-label accumulators (PSRAM; worst case one label per 2 px in noise)
static uint8_t*  g_mask  = nullptr;   // 0/1/2
static uint8_t*  g_eroded = nullptr;  // open() scratch
static uint32_t* g_stack = nullptr;
static uint16_t* g_area  = nullptr;
static uint32_t* g_sumX  = nullptr;
static uint32_t* g_sumY  = nullptr;
static uint32_t* g_sumR  = nullptr;
static uint32_t* g_sumG  = nullptr;
static uint32_t* g_sumB  = nullptr;
static uint16_t* g_loX   = nullptr;
static uint16_t* g_loY   = nullptr;
static uint16_t* g_hiX   = nullptr;
static uint16_t* g_hiY   = nullptr;

static bool btAlloc() {
  if (!g_mask)  g_mask  = (uint8_t*)  ps_malloc(GRAY_LEN);
  if (!g_eroded) g_eroded = (uint8_t*) ps_malloc(GRAY_LEN);
  if (!g_stack) g_stack = (uint32_t*) ps_malloc(GRAY_LEN * sizeof(uint32_t));
  if (!g_area)  g_area  = (uint16_t*) ps_malloc((GRAY_LEN / 2) * sizeof(uint16_t));
  if (!g_sumX)  g_sumX  = (uint32_t*) ps_malloc((GRAY_LEN / 2) * sizeof(uint32_t));
  if (!g_sumY)  g_sumY  = (uint32_t*) ps_malloc((GRAY_LEN / 2) * sizeof(uint32_t));
  if (!g_sumR)  g_sumR  = (uint32_t*) ps_malloc((GRAY_LEN / 2) * sizeof(uint32_t));
  if (!g_sumG)  g_sumG  = (uint32_t*) ps_malloc((GRAY_LEN / 2) * sizeof(uint32_t));
  if (!g_sumB)  g_sumB  = (uint32_t*) ps_malloc((GRAY_LEN / 2) * sizeof(uint32_t));
  if (!g_loX)   g_loX   = (uint16_t*) ps_malloc((GRAY_LEN / 2) * sizeof(uint16_t));
  if (!g_loY)   g_loY   = (uint16_t*) ps_malloc((GRAY_LEN / 2) * sizeof(uint16_t));
  if (!g_hiX)   g_hiX   = (uint16_t*) ps_malloc((GRAY_LEN / 2) * sizeof(uint16_t));
  if (!g_hiY)   g_hiY   = (uint16_t*) ps_malloc((GRAY_LEN / 2) * sizeof(uint16_t));
  return g_mask && g_eroded && g_stack && g_area && g_sumX && g_sumY && g_sumR &&
         g_sumG && g_sumB && g_loX && g_loY && g_hiX && g_hiY;
}

static inline void btUnpack(uint16_t v, uint8_t* r, uint8_t* g, uint8_t* b) {
  *r = ((v >> 11) & 0x1F) * 255 / 31;
  *g = ((v >> 5) & 0x3F) * 255 / 63;
  *b = (v & 0x1F) * 255 / 31;
}

// hue/sat/val → color name (OpenCV hue 0-179); neutrals first
static const char* btColorName(int h, int s, int v) {
  if (v < 60) return "black";
  if (s < 45) return v > 150 ? "white" : "gray";
  if (h < 0)  return "unknown";
  if (h <= 10 || h >= 170) return "red";
  if (h <= 22) return "orange";
  if (h <= 35) return "yellow";
  if (h <= 85) return "green";
  if (h <= 130) return "blue";
  if (h <= 165) return "purple";
  return "pink";
}

// circular hue distance on the 0-179 OpenCV scale
static int btHueDist(int a, int b) {
  int d = abs(a - b);
  return d > 90 ? 180 - d : d;
}

int balltrackExtract(const uint8_t* rgb565, const uint8_t* baseRgb565,
                     BallDetection* out, int maxOut) {
  if (!btAlloc()) return 0;

  // diff mask: max per-channel absdiff
  for (int i = 0; i < GRAY_LEN; i++) {
    uint16_t a = rgb565[i * 2] | (rgb565[i * 2 + 1] << 8);
    uint16_t b = baseRgb565[i * 2] | (baseRgb565[i * 2 + 1] << 8);
    uint8_t ar, ag, ab, br, bg, bb;
    btUnpack(a, &ar, &ag, &ab);
    btUnpack(b, &br, &bg, &bb);
    int dr = ar - br, dg = ag - bg, db = ab - bb;
    if (dr < 0) dr = -dr; if (dg < 0) dg = -dg; if (db < 0) db = -db;
    int d = dr > dg ? dr : dg; if (db > d) d = db;
    g_mask[i] = (d > BT_DIFF_THRESH) ? 1 : 0;
  }

  // 3x3 morphological open: erode into g_eroded, dilate back into g_mask.
  // Removes speckles and thin bridges; balls (~10 px across) lose one ring only.
  {
    memset(g_eroded, 0, GRAY_LEN);
    for (int y = 1; y < GRAY_H - 1; y++) {
      for (int x = 1; x < GRAY_W - 1; x++) {
        bool full = true;
        for (int dy = -1; dy <= 1 && full; dy++)
          for (int dx = -1; dx <= 1; dx++)
            if (!g_mask[(y + dy) * GRAY_W + (x + dx)]) { full = false; break; }
        if (full) g_eroded[y * GRAY_W + x] = 1;
      }
    }
    memset(g_mask, 0, GRAY_LEN);
    for (int y = 0; y < GRAY_H; y++) {
      for (int x = 0; x < GRAY_W; x++) {
        if (!g_eroded[y * GRAY_W + x]) continue;
        for (int dy = -1; dy <= 1; dy++) {
          int ny = y + dy; if (ny < 0 || ny >= GRAY_H) continue;
          for (int dx = -1; dx <= 1; dx++) {
            int nx = x + dx; if (nx < 0 || nx >= GRAY_W) continue;
            g_mask[ny * GRAY_W + nx] = 1;
          }
        }
      }
    }
  }

  // label blobs (BFS), accumulate per-label stats
  uint16_t nLabels = 0;
  const uint16_t MAX_LABELS = GRAY_LEN / 2;
  for (int start = 0; start < GRAY_LEN; start++) {
    if (g_mask[start] != 1) continue;
    if (nLabels >= MAX_LABELS) break;
    nLabels++;
    uint16_t L = nLabels;
    uint32_t sp = 0;
    g_stack[sp++] = start;
    g_mask[start] = 2;
    uint16_t area = 0;
    uint32_t sx = 0, sy = 0, sr = 0, sg = 0, sb = 0;
    uint16_t loX = GRAY_W, loY = GRAY_H, hiX = 0, hiY = 0;
    while (sp > 0) {
      uint32_t p = g_stack[--sp];
      int x = p % GRAY_W, y = p / GRAY_W;
      area++; sx += x; sy += y;
      uint16_t pv = rgb565[p * 2] | (rgb565[p * 2 + 1] << 8);
      uint8_t pr, pg, pb;
      btUnpack(pv, &pr, &pg, &pb);
      sr += pr; sg += pg; sb += pb;
      if (x < loX) loX = x; if (x > hiX) hiX = x;
      if (y < loY) loY = y; if (y > hiY) hiY = y;
      const int dx[4] = {1, -1, 0, 0};
      const int dy[4] = {0, 0, 1, -1};
      for (int k = 0; k < 4; k++) {
        int nx = x + dx[k], ny = y + dy[k];
        if (nx < 0 || ny < 0 || nx >= GRAY_W || ny >= GRAY_H) continue;
        uint32_t np = ny * GRAY_W + nx;
        if (g_mask[np] == 1) { g_mask[np] = 2; g_stack[sp++] = np; }
      }
    }
    uint16_t idx = L - 1;
    g_area[idx] = area; g_sumX[idx] = sx; g_sumY[idx] = sy;
    g_sumR[idx] = sr;  g_sumG[idx] = sg; g_sumB[idx] = sb;
    g_loX[idx] = loX; g_loY[idx] = loY; g_hiX[idx] = hiX; g_hiY[idx] = hiY;
  }

  // ball size reference from calibration (fall back to a sane default)
  uint16_t radiusRef = calibBallRadiusPx();
  if (!radiusRef) radiusRef = 5;
  float areaRef = PI * radiusRef * radiusRef;
  float areaMin = areaRef * 0.25f, areaMax = areaRef * 4.0f;

  // calibration ball color samples (nearest-sample classification)
  uint8_t sh[8], ss[8], sv[8];
  int nSamples = calibBallColors(sh, ss, sv, 8);

  float H[9];
  bool haveH = calibHomography(H);

  int n = 0;
  for (uint16_t i = 0; i < nLabels && n < maxOut; i++) {
    float area = g_area[i];
    if (area < areaMin || area > areaMax) continue;
    float w = g_hiX[i] - g_loX[i] + 1, h = g_hiY[i] - g_loY[i] + 1;
    float aspect = w / h;
    if (aspect < 0.5f || aspect > 2.0f) continue;
    float extent = area / (w * h);
    if (extent < 0.45f) continue;

    BallDetection* d = &out[n];
    d->x = (uint8_t)(g_sumX[i] / g_area[i]);
    d->y = (uint8_t)(g_sumY[i] / g_area[i]);
    d->r = (uint8_t)sqrtf(area / PI);
    int cnt = (int)(area / areaRef + 0.5f);
    d->count = (uint8_t)constrain(cnt, 1, 4);

    // color from blob mean RGB
    uint8_t mr = (uint8_t)(g_sumR[i] / g_area[i]);
    uint8_t mg = (uint8_t)(g_sumG[i] / g_area[i]);
    uint8_t mb = (uint8_t)(g_sumB[i] / g_area[i]);
    int hh = 0, sats = 0, vv = 0;
    {
      float rf = mr / 255.0f, gf = mg / 255.0f, bf = mb / 255.0f;
      float mx = fmaxf(rf, fmaxf(gf, bf)), mn = fminf(rf, fminf(gf, bf));
      float dd = mx - mn;
      float hue = 0;
      if (dd > 0.0001f) {
        if (mx == rf)      hue = 60.0f * fmodf(((gf - bf) / dd), 6.0f);
        else if (mx == gf) hue = 60.0f * (((bf - rf) / dd) + 2.0f);
        else               hue = 60.0f * (((rf - gf) / dd) + 4.0f);
        if (hue < 0) hue += 360.0f;
      }
      hh = (int)(hue / 2.0f);
      sats = mx < 0.0001f ? 0 : (int)(dd / mx * 255.0f);
      vv = (int)(mx * 255.0f);
    }
    if (nSamples > 0 && sats >= 45) {
      // nearest calibration sample wins, then name THAT sample's hue
      int best = 0, bestD = 999;
      for (int k = 0; k < nSamples; k++) {
        int dd = btHueDist(hh, sh[k]);
        if (dd < bestD) { bestD = dd; best = k; }
      }
      strncpy(d->color, btColorName(sh[best], ss[best], sv[best]), sizeof(d->color) - 1);
    } else {
      strncpy(d->color, btColorName(hh, sats, vv), sizeof(d->color) - 1);
    }
    d->color[sizeof(d->color) - 1] = 0;

    d->xmm = d->ymm = 0.0f;
    if (haveH) homographyMap(H, (float)d->x, (float)d->y, &d->xmm, &d->ymm);
    n++;
  }
  return n;
}
