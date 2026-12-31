/*
 * escape_protocol.h — ESP-NOW protocol for the AI Escape Room mode
 *
 * Shared between:
 *   firmware/Remote_C6/Stage4_Escape_Remote/escape_protocol.h   (game engine)
 *   firmware/CameraBox_S3/Stage3_CameraServer/escape_protocol.h (perception box)
 * KEEP BOTH COPIES IN SYNC. (Same convention as the Stage 1A/Stage 3 DiagPacket.)
 *
 * Transport: ESP-NOW broadcast, channel 1, same link as the billiards
 * DiagPacket. Receivers tell the two packet families apart by length
 * (sizeof(EscapePacket) != sizeof(DiagPacket)) and by senderRole.
 *
 * Flow:
 *   Remote ─ ESC_BADGE_EVENT ──▶ Box   (badge locked in: ring color + audio cue)
 *   Remote ─ ESC_VERIFY_REQ ───▶ Box   (judge whatever gets held up to the lens)
 *   Box    ─ ESC_VERIFY_RESULT ▶ Remote (match/no-match + identified label)
 *   Remote ─ ESC_ENROLL_REQ ───▶ Box   (GM teach-in of a new object)
 *   Box    ─ ESC_ENROLL_RESULT ▶ Remote (new object id + dominant hue)
 *   Remote ─ ESC_RING_CMD ─────▶ Box   (attract/trap effects)
 *   Box    ─ ESC_ACK ──────────▶ Remote
 *
 * Object signatures (hist + Hu moments) never cross ESP-NOW — too big.
 * They live on the box SD at /escape/objects.jsonl; only small summaries
 * (id, dominant hue, blob area) come back in ESC_ENROLL_RESULT.
 */
#pragma once
#include <stdint.h>

// ── MESSAGE TYPES ─────────────────────────────────────────────────────────────
enum EscMsgType : uint8_t {
  ESC_BADGE_EVENT    = 1,   // Remote → Box
  ESC_VERIFY_REQ     = 2,   // Remote → Box
  ESC_VERIFY_RESULT  = 3,   // Box → Remote
  ESC_ENROLL_REQ     = 4,   // Remote → Box
  ESC_ENROLL_RESULT  = 5,   // Box → Remote
  ESC_RING_CMD       = 6,   // Remote → Box
  ESC_ACK            = 7    // Box → Remote
};

// ── JUDGE TYPES (ESC_VERIFY_REQ.judge) ────────────────────────────────────────
enum EscJudge : uint8_t {
  ESC_JUDGE_COLOR    = 0,   // text = color name ("red"), no enrollment needed
  ESC_JUDGE_OBJECT   = 1,   // text = enrolled object name ("brass_key")
  ESC_JUDGE_IMAGENET = 2    // text = imagenet class (optional, TFLite build)
};

// ── VERIFY STATUS (ESC_VERIFY_RESULT.status) ──────────────────────────────────
enum EscVerifyStatus : uint8_t {
  ESC_VSTATUS_NONE     = 0,
  ESC_VSTATUS_PENDING  = 1,   // waiting for an object in ToF range
  ESC_VSTATUS_MATCH    = 2,
  ESC_VSTATUS_NO_MATCH = 3,
  ESC_VSTATUS_TIMEOUT  = 4,   // nothing shown before timeoutMs
  ESC_VSTATUS_BUSY     = 5,   // box occupied (stream/billiards capture)
  ESC_VSTATUS_ERROR    = 6    // no baseline / no objects enrolled / camera fail
};

// ── RING PATTERNS (ESC_RING_CMD.ringPattern) ──────────────────────────────────
enum EscRingPattern : uint8_t {
  ESC_RING_OFF         = 0,
  ESC_RING_SOLID       = 1,   // r/g/b
  ESC_RING_PULSE_WHITE = 2,   // verify illumination
  ESC_RING_SPIN_CYAN   = 3,   // processing
  ESC_RING_FLASH_GREEN = 4,   // success
  ESC_RING_FLASH_RED   = 5,   // failure / trap
  ESC_RING_RAINBOW     = 6    // victory
};

// ── ENROLL RESULT STATUS ──────────────────────────────────────────────────────
enum EscEnrollStatus : uint8_t {
  ESC_ENROLL_OK        = 0,
  ESC_ENROLL_NO_OBJECT = 1,   // nothing in ToF range before timeout
  ESC_ENROLL_FULL      = 2,   // object DB at capacity
  ESC_ENROLL_ERROR     = 3
};

#define ESC_MAX_OBJECTS  24
#define ESC_TEXT_LEN     24

// ── PACKET (54 bytes packed, well under the 250-byte ESP-NOW limit) ───────────
typedef struct __attribute__((packed)) {
  uint8_t  senderRole;    // 1 = Remote (C6), 2 = Camera Box (S3)
  uint8_t  msgType;       // EscMsgType
  uint32_t seqId;

  uint8_t  id;            // riddle id (VERIFY) or assigned object id (ENROLL_RESULT)
  uint8_t  judge;         // EscJudge (VERIFY_REQ)
  uint8_t  status;        // EscVerifyStatus (VERIFY_RESULT) / EscEnrollStatus (ENROLL_RESULT)
  uint8_t  confidence;    // 0-255 (VERIFY_RESULT)

  uint8_t  r, g, b;       // badge LED color (BADGE_EVENT) / ring color (RING_CMD)
  uint8_t  useLed;        // BADGE_EVENT: light the ring with r/g/b
  uint8_t  audioCueId;    // BADGE_EVENT: 0 = none, else /audio/cue_<n>.wav

  uint8_t  rfidUid[7];    // BADGE_EVENT
  uint8_t  rfidLen;       // BADGE_EVENT

  uint8_t  hue;           // ENROLL_RESULT: dominant hue, OpenCV scale 0-179
  uint8_t  ringPattern;   // RING_CMD: EscRingPattern
  uint16_t blobArea;      // ENROLL_RESULT: blob area in px (160x120 frame)

  uint32_t timeoutMs;     // VERIFY_REQ / ENROLL_REQ: object-wait timeout

  char     text[ESC_TEXT_LEN];  // VERIFY_REQ: target name | VERIFY_RESULT: identified label
                                // ENROLL_REQ: requested object name
} EscapePacket;

// sanity: must stay distinguishable from DiagPacket (25 bytes) and ≤ 250
static_assert(sizeof(EscapePacket) == 54, "EscapePacket layout changed — sync both copies!");
