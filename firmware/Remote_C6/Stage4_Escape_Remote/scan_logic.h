/*
 * scan_logic.h — RFID hit-rate window + badge lock-in (pure logic, no Arduino)
 *
 * Hit rate: sliding window over read-hit timestamps gives a "hot and cold"
 * proximity feel from the PN532's 2-6 cm read range.
 * Lock-in: the same UID held steadily for the lock window validates the badge.
 *
 * Host-compilable: included by test/host_tests.cpp.
 */
#pragma once
#include <stdint.h>
#include <string.h>

#define HITRATE_MAX_HITS 16

struct HitRate {
  uint32_t windowMs;
  uint32_t hits[HITRATE_MAX_HITS];
  uint8_t  head;   // next write position (ring buffer)
};

#define HITRATE_EMPTY 0xFFFFFFFFUL

inline void hitrateInit(HitRate* h, uint32_t windowMs) {
  h->windowMs = windowMs;
  h->head = 0;
  for (uint8_t i = 0; i < HITRATE_MAX_HITS; i++) h->hits[i] = HITRATE_EMPTY;
}

inline void hitrateAdd(HitRate* h, uint32_t nowMs) {
  h->hits[h->head] = nowMs;
  h->head = (h->head + 1) % HITRATE_MAX_HITS;
}

// valid hits in [nowMs - windowMs, nowMs]
inline uint8_t hitrateCount(const HitRate* h, uint32_t nowMs) {
  uint8_t n = 0;
  for (uint8_t i = 0; i < HITRATE_MAX_HITS; i++) {
    if (h->hits[i] == HITRATE_EMPTY) continue;
    if ((uint32_t)(nowMs - h->hits[i]) <= h->windowMs) n++;
  }
  return n;
}

// hits/sec x10 (integer math): count * 1000 / window * 10
inline uint16_t hitratePerSecX10(const HitRate* h, uint32_t nowMs) {
  if (!h->windowMs) return 0;
  return (uint16_t)((hitrateCount(h, nowMs) * 10000UL) / h->windowMs);
}

// proximity tiers: 0 = nothing, 1 = edge of range (1-2 hits/s), 2 = close (3+)
inline uint8_t hitrateTier(const HitRate* h, uint32_t nowMs) {
  uint16_t r10 = hitratePerSecX10(h, nowMs);
  if (r10 == 0)  return 0;
  if (r10 <= 25) return 1;
  return 2;
}

// ── LOCK-IN ───────────────────────────────────────────────────────────────────
#define LOCKIN_UID_MAX 7

struct RfidLockIn {
  uint8_t  uid[LOCKIN_UID_MAX];
  uint8_t  uidLen;
  uint32_t sinceMs;
  bool     tracking;
};

inline void lockinReset(RfidLockIn* l) { memset(l, 0, sizeof(*l)); }

// Feed every poll result. uid=nullptr means "no card this poll" and breaks the
// streak. Returns true once, when the same UID has been held for lockMs.
inline bool lockinUpdate(RfidLockIn* l, const uint8_t* uid, uint8_t uidLen,
                         uint32_t nowMs, uint32_t lockMs) {
  if (!uid) { l->tracking = false; return false; }
  bool same = l->tracking && l->uidLen == uidLen &&
              memcmp(l->uid, uid, uidLen) == 0;
  if (!same) {
    memcpy(l->uid, uid, uidLen > LOCKIN_UID_MAX ? LOCKIN_UID_MAX : uidLen);
    l->uidLen = uidLen;
    l->sinceMs = nowMs;
    l->tracking = true;
    return false;
  }
  return (uint32_t)(nowMs - l->sinceMs) >= lockMs;
}
