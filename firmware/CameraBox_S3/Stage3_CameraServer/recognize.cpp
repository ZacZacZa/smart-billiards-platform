/*
 * recognize.cpp — enrolled-object recognition math (plain C, no libs)
 *
 * Port of vision/mock_camera_box.py esc_extract_signature / esc_score.
 * Work buffers come from PSRAM (XIAO S3 has 8 MB OPI PSRAM).
 */
#include <Arduino.h>
#include <math.h>
#include <string.h>
#include "recognize.h"

// work buffers (allocated lazily in PSRAM)
static uint8_t*  g_mask    = nullptr;   // ESC_FRAME_PX: 0 bg, 1 fg-unvisited, 2 visited, 255 blob
static uint16_t* g_label   = nullptr;   // component id per px
static uint32_t* g_stack   = nullptr;   // BFS stack of px indices
static uint8_t*  g_blob    = nullptr;   // filled blob mask 0/255

static bool allocBuffers() {
  if (!g_mask)  g_mask  = (uint8_t*)  ps_malloc(ESC_FRAME_PX);
  if (!g_label) g_label = (uint16_t*) ps_malloc(ESC_FRAME_PX * sizeof(uint16_t));
  if (!g_stack) g_stack = (uint32_t*) ps_malloc(ESC_FRAME_PX * sizeof(uint32_t));
  if (!g_blob)  g_blob  = (uint8_t*)  ps_malloc(ESC_FRAME_PX);
  return g_mask && g_label && g_stack && g_blob;
}

// ── PIXEL HELPERS ─────────────────────────────────────────────────────────────
static inline void rgb565Unpack(uint16_t v, uint8_t* r, uint8_t* g, uint8_t* b) {
  *r = ((v >> 11) & 0x1F) * 255 / 31;
  *g = ((v >> 5) & 0x3F) * 255 / 63;
  *b = (v & 0x1F) * 255 / 31;
}

uint8_t escRgb565Gray(const uint8_t* rgb565, int px) {
  uint16_t v = rgb565[px * 2] | (rgb565[px * 2 + 1] << 8);
  uint8_t r, g, b;
  rgb565Unpack(v, &r, &g, &b);
  return (uint8_t)((r * 77 + g * 150 + b * 29) >> 8);
}

// HSV with OpenCV scales: H 0-179, S 0-255, V 0-255 (integer math)
static inline void rgbToHsv(uint8_t r, uint8_t g, uint8_t b, int* H, int* S, int* V) {
  int mx = max(r, max(g, b)), mn = min(r, min(g, b));
  int d = mx - mn;
  *V = mx;
  *S = mx ? (d * 255) / mx : 0;
  if (!d) { *H = 0; return; }
  int h;
  if (mx == r)      h = ((g - b) * 30) / d;
  else if (mx == g) h = 60 + ((b - r) * 30) / d;
  else              h = 120 + ((r - g) * 30) / d;
  if (h < 0) h += 180;
  *H = h % 180;
}

// ── HOLE FILL (border BFS on the inverse mask; mirrors the mock floodFill) ───
static void buildFilledBlob(uint16_t label, int area) {
  (void)area;
  for (int i = 0; i < ESC_FRAME_PX; i++) g_blob[i] = (g_label[i] == label) ? 255 : 0;
  // flood background from all border background pixels
  uint32_t sp = 0;
  for (int x = 0; x < ESC_FRAME_W; x++) {
    if (g_blob[x] == 0) g_stack[sp++] = x;
    int b = (ESC_FRAME_H - 1) * ESC_FRAME_W + x;
    if (g_blob[b] == 0) g_stack[sp++] = b;
  }
  for (int y = 0; y < ESC_FRAME_H; y++) {
    if (g_blob[y * ESC_FRAME_W] == 0) g_stack[sp++] = y * ESC_FRAME_W;
    if (g_blob[y * ESC_FRAME_W + ESC_FRAME_W - 1] == 0)
      g_stack[sp++] = y * ESC_FRAME_W + ESC_FRAME_W - 1;
  }
  for (uint32_t i = 0; i < sp; i++) g_blob[g_stack[i]] = 128;  // reachable background
  while (sp > 0) {
    uint32_t p = g_stack[--sp];
    int x = p % ESC_FRAME_W, y = p / ESC_FRAME_W;
    const int dx[4] = {1, -1, 0, 0};
    const int dy[4] = {0, 0, 1, -1};
    for (int k = 0; k < 4; k++) {
      int nx = x + dx[k], ny = y + dy[k];
      if (nx < 0 || ny < 0 || nx >= ESC_FRAME_W || ny >= ESC_FRAME_H) continue;
      uint32_t np = ny * ESC_FRAME_W + nx;
      if (g_blob[np] == 0) {
        g_blob[np] = 128;
        g_stack[sp++] = np;
      }
    }
  }
  // anything not reachable background becomes blob (holes filled)
  for (int i = 0; i < ESC_FRAME_PX; i++) g_blob[i] = (g_blob[i] == 128) ? 0 : 255;
}

// ── HU MOMENTS (on the filled blob silhouette) ────────────────────────────────
static void computeHu(const uint8_t* blob, float hu[7]) {
  double m00 = 0, m10 = 0, m01 = 0, m20 = 0, m02 = 0, m11 = 0, m30 = 0, m03 = 0, m21 = 0, m12 = 0;
  for (int y = 0; y < ESC_FRAME_H; y++) {
    for (int x = 0; x < ESC_FRAME_W; x++) {
      if (!blob[y * ESC_FRAME_W + x]) continue;
      m00 += 1;
      m10 += x; m01 += y;
      m20 += (double)x * x; m02 += (double)y * y; m11 += (double)x * y;
      m30 += (double)x * x * x; m03 += (double)y * y * y;
      m21 += (double)x * x * y;   m12 += (double)x * y * y;
    }
  }
  if (m00 < 1) { for (int i = 0; i < 7; i++) hu[i] = 0; return; }
  double xb = m10 / m00, yb = m01 / m00;
  double mu20 = m20 / m00 - xb * xb;
  double mu02 = m02 / m00 - yb * yb;
  double mu11 = m11 / m00 - xb * yb;
  double mu30 = m30 / m00 - 3 * xb * (m20 / m00) + 2 * xb * xb * xb;
  double mu03 = m03 / m00 - 3 * yb * (m02 / m00) + 2 * yb * yb * yb;
  double mu21 = m21 / m00 - 2 * xb * (m11 / m00) - yb * (m20 / m00) + 2 * xb * xb * yb;
  double mu12 = m12 / m00 - 2 * yb * (m11 / m00) - xb * (m02 / m00) + 2 * xb * yb * yb;

  // normalized central moments nu_pq = mu_pq / m00^((p+q)/2 + 1)
  double n20 = mu20 / (m00 * m00);
  double n02 = mu02 / (m00 * m00);
  double n11 = mu11 / (m00 * m00);
  double m52 = m00 * m00 * sqrt(m00);  // m00^2.5
  double n30 = mu30 / m52, n03 = mu03 / m52, n21 = mu21 / m52, n12 = mu12 / m52;

  hu[0] = (float)(n20 + n02);
  hu[1] = (float)((n20 - n02) * (n20 - n02) + 4 * n11 * n11);
  hu[2] = (float)((n30 - 3 * n12) * (n30 - 3 * n12) + (3 * n21 - n03) * (3 * n21 - n03));
  hu[3] = (float)((n30 + n12) * (n30 + n12) + (n21 + n03) * (n21 + n03));
  hu[4] = (float)((n30 - 3 * n12) * (n30 + n12) *
                  ((n30 + n12) * (n30 + n12) - 3 * (n21 + n03) * (n21 + n03)) +
                  (3 * n21 - n03) * (n21 + n03) *
                  (3 * (n30 + n12) * (n30 + n12) - (n21 + n03) * (n21 + n03)));
  hu[5] = (float)((n20 - n02) * ((n30 + n12) * (n30 + n12) - (n21 + n03) * (n21 + n03)) +
                  4 * n11 * (n30 + n12) * (n21 + n03));
  hu[6] = (float)((3 * n21 - n03) * (n30 + n12) *
                  ((n30 + n12) * (n30 + n12) - 3 * (n21 + n03) * (n21 + n03)) -
                  (n30 - 3 * n12) * (n21 + n03) *
                  (3 * (n30 + n12) * (n30 + n12) - (n21 + n03) * (n21 + n03)));
}

// ── PUBLIC API ────────────────────────────────────────────────────────────────
bool escExtractSignature(const uint8_t* rgb565, const uint8_t* baseGray, EscSignature* out) {
  if (!allocBuffers()) return false;

  // luma of the candidate frame (computed on the fly for the diff)
  int bbox[4];
  uint16_t label = 0;
  // build diff mask directly (avoid a second gray buffer)
  for (int i = 0; i < ESC_FRAME_PX; i++) {
    int d = (int)escRgb565Gray(rgb565, i) - (int)baseGray[i];
    if (d < 0) d = -d;
    g_mask[i] = (d > ESC_DIFF_THRESH) ? 1 : 0;
  }
  // largestBlob expects the mask in g_mask already — inline its labeling here
  memset(g_label, 0, ESC_FRAME_PX * sizeof(uint16_t));
  uint16_t nextLabel = 0, bestLabel = 0;
  int bestArea = 0;
  int bestBox[4] = {0, 0, 0, 0};
  for (int start = 0; start < ESC_FRAME_PX; start++) {
    if (g_mask[start] != 1) continue;
    if (++nextLabel == 0) nextLabel = 1;
    uint32_t sp = 0;
    g_stack[sp++] = start;
    g_mask[start] = 2;
    g_label[start] = nextLabel;
    int area = 0;
    int minX = ESC_FRAME_W, minY = ESC_FRAME_H, maxX = 0, maxY = 0;
    while (sp > 0) {
      uint32_t p = g_stack[--sp];
      int x = p % ESC_FRAME_W, y = p / ESC_FRAME_W;
      area++;
      if (x < minX) minX = x; if (x > maxX) maxX = x;
      if (y < minY) minY = y; if (y > maxY) maxY = y;
      const int dx[4] = {1, -1, 0, 0};
      const int dy[4] = {0, 0, 1, -1};
      for (int k = 0; k < 4; k++) {
        int nx = x + dx[k], ny = y + dy[k];
        if (nx < 0 || ny < 0 || nx >= ESC_FRAME_W || ny >= ESC_FRAME_H) continue;
        uint32_t np = ny * ESC_FRAME_W + nx;
        if (g_mask[np] == 1) {
          g_mask[np] = 2;
          g_label[np] = (uint16_t)nextLabel;
          g_stack[sp++] = np;
        }
      }
    }
    if (area > bestArea) {
      bestArea = area; bestLabel = nextLabel;
      bestBox[0] = minX; bestBox[1] = minY; bestBox[2] = maxX; bestBox[3] = maxY;
    }
  }
  memcpy(bbox, bestBox, sizeof(bbox));
  label = bestLabel;
  if (bestArea < ESC_MIN_BLOB_AREA || label == 0) return false;

  buildFilledBlob(label, bestArea);

  // hue histogram over saturated/bright blob pixels
  float hist[ESC_HIST_BINS] = {};
  int colored = 0;
  for (int i = 0; i < ESC_FRAME_PX; i++) {
    if (g_blob[i] != 255) continue;
    uint16_t v = rgb565[i * 2] | (rgb565[i * 2 + 1] << 8);
    uint8_t r, g, b;
    rgb565Unpack(v, &r, &g, &b);
    int H, S, V;
    rgbToHsv(r, g, b, &H, &S, &V);
    if (S < ESC_SAT_MIN || V < ESC_VAL_MIN) continue;
    int bin = H / 10;
    if (bin > ESC_HIST_BINS - 1) bin = ESC_HIST_BINS - 1;
    hist[bin] += 1.0f;
    colored++;
  }
  memset(out->hist, 0, sizeof(out->hist));
  out->hue = -1;
  if (colored >= 20) {
    int dom = 0;
    for (int i = 0; i < ESC_HIST_BINS; i++) {
      out->hist[i] = hist[i] / colored;
      if (hist[i] > hist[dom]) dom = i;
    }
    out->hue = dom * 10 + 5;
  }

  computeHu(g_blob, out->hu);
  int w = bbox[2] - bbox[0] + 1, h = bbox[3] - bbox[1] + 1;
  out->aspect = (float)w / (float)h;
  out->extent = (float)bestArea / (float)(w * h);
  out->area   = (uint16_t)bestArea;
  return true;
}

// Pearson correlation, identical to cv2.compareHist(HISTCMP_CORREL)
static float histCorr(const float* a, const float* b) {
  double ma = 0, mb = 0;
  for (int i = 0; i < ESC_HIST_BINS; i++) { ma += a[i]; mb += b[i]; }
  ma /= ESC_HIST_BINS; mb /= ESC_HIST_BINS;
  double num = 0, da = 0, db = 0;
  for (int i = 0; i < ESC_HIST_BINS; i++) {
    double xa = a[i] - ma, xb = b[i] - mb;
    num += xa * xb; da += xa * xa; db += xb * xb;
  }
  double den = sqrt(da * db);
  return den > 0 ? (float)(num / den) : 0.0f;
}

// log transform, same formula as the mock's esc_hu_vec()
static void huVec(const float* hu, float* out) {
  for (int i = 0; i < 7; i++) {
    out[i] = hu[i] != 0 ? copysignf(log10f(fabsf(hu[i])), hu[i]) : 0.0f;
  }
}

float escScore(const EscSignature* a, const EscSignature* b) {
  float histDist = 1.0f - histCorr(a->hist, b->hist);
  float va[7], vb[7];
  huVec(a->hu, va);
  huVec(b->hu, vb);
  float huDist = 0;
  for (int i = 0; i < 7; i++) huDist += fabsf(va[i] - vb[i]);
  huDist /= 7.0f;
  float huNorm = huDist / ESC_HU_REF;
  if (huNorm > 1.0f) huNorm = 1.0f;
  float score = ESC_HIST_WEIGHT * histDist + ESC_HU_WEIGHT * huNorm;
  float conf = 1.0f - score;
  return conf < 0 ? 0 : conf;
}

// ── COLOR TABLE (mirror ESC_COLOR_RANGES in the mock) ────────────────────────
struct EscColorRange { const char* name; int16_t hMin, hMax; };
static const EscColorRange ESC_COLOR_TABLE[] = {
  {"red",      0,  10},
  {"red",    170, 179},
  {"orange",  11,  22},
  {"yellow",  23,  35},
  {"green",   36,  85},
  {"blue",    86, 130},
  {"purple", 131, 165},
};

const char* escColorName(int16_t hue) {
  if (hue < 0) return "unknown";
  for (const auto& c : ESC_COLOR_TABLE) {
    if (hue >= c.hMin && hue <= c.hMax) return c.name;
  }
  return "unknown";
}
