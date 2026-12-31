/*
 * espnow_link.cpp — ESP-NOW transport (see header)
 *
 * The DiagPacket struct below must match Stage 1A / espnow_relay.cpp exactly
 * (25 bytes packed). EscapePacket comes from escape_protocol.h (54 bytes).
 * Receivers discriminate by packet length.
 */
#include "espnow_link.h"
#include "config.h"
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>

// ── DiagPacket (mirror of the Stage 1A/Stage 3 struct — keep in sync) ────────
typedef struct __attribute__((packed)) {
  uint8_t  senderRole;
  uint8_t  msgType;
  uint32_t seqId;
  char     lastKey;
  bool     btnPressed;
  uint8_t  rfidUid[7];
  uint8_t  rfidLen;
  uint16_t tofDistMm;
  int16_t  pitchDeg10;
  int16_t  rollDeg10;
  uint8_t  hwFlags;
  uint16_t shotCount;
} DiagPacket;
static_assert(sizeof(DiagPacket) == 25, "DiagPacket drifted from the box copy!");

static const uint8_t BROADCAST_MAC[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

static EscapePacket   txPkt = {};
static uint32_t       txSeq = 0;
static volatile bool     gotCamHb = false;
static volatile uint32_t lastHbMs = 0;
static volatile uint16_t camTofMm = 0;

static volatile bool        gotVerifyResult = false;
static volatile bool        gotEnrollResult = false;
static EscapePacket         verifyResultPkt;
static EscapePacket         enrollResultPkt;

// ── XIAO C6 ANTENNA CONFIG (onboard ceramic; from Stage 1A) ──────────────────
static void configureC6Antenna() {
#ifdef WIFI_ENABLE
  pinMode(WIFI_ENABLE, OUTPUT);
  digitalWrite(WIFI_ENABLE, LOW);
#else
  pinMode(3, OUTPUT);
  digitalWrite(3, LOW);
#endif
#ifdef WIFI_ANT_CONFIG
  pinMode(WIFI_ANT_CONFIG, OUTPUT);
  digitalWrite(WIFI_ANT_CONFIG, LOW);
#else
  pinMode(14, OUTPUT);
  digitalWrite(14, LOW);
#endif
}

#if defined(ESP_ARDUINO_VERSION) && (ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 0, 0))
static void onDataRecv(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
#else
static void onDataRecv(const uint8_t* mac, const uint8_t* data, int len) {
#endif
  if (len == sizeof(DiagPacket)) {
    DiagPacket tmp;
    memcpy(&tmp, data, sizeof(DiagPacket));
    if (tmp.senderRole == 2) {
      camTofMm = tmp.tofDistMm;
      lastHbMs = millis();
      gotCamHb = true;
    }
    return;
  }
  if (len == sizeof(EscapePacket)) {
    EscapePacket tmp;
    memcpy(&tmp, data, sizeof(EscapePacket));
    if (tmp.senderRole != 2) return;
    if (tmp.msgType == ESC_VERIFY_RESULT) {
      memcpy((void*)&verifyResultPkt, &tmp, sizeof(tmp));
      gotVerifyResult = true;
    } else if (tmp.msgType == ESC_ENROLL_RESULT) {
      memcpy((void*)&enrollResultPkt, &tmp, sizeof(tmp));
      gotEnrollResult = true;
    }
  }
}

void espnowInit() {
  configureC6Antenna();
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  esp_wifi_set_promiscuous(true);
  esp_wifi_set_channel(ESPNOW_CHANNEL, WIFI_SECOND_CHAN_NONE);
  esp_wifi_set_promiscuous(false);

  Serial.print("[LINK] Remote MAC: ");
  Serial.println(WiFi.macAddress());

  if (esp_now_init() != ESP_OK) {
    Serial.println("[ERR] ESP-NOW init failed");
    return;
  }
  esp_now_register_recv_cb(onDataRecv);
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, BROADCAST_MAC, 6);
  peer.channel = ESPNOW_CHANNEL;
  peer.encrypt = false;
  esp_now_add_peer(&peer);
}

bool     espnowCamOnline()  { return gotCamHb && (millis() - lastHbMs) < 3500; }
uint16_t espnowCamTofMm()   { return camTofMm; }

static void send(EscapePacket* p) {
  p->senderRole = 1;
  p->seqId = ++txSeq;
  esp_now_send(BROADCAST_MAC, (const uint8_t*)p, sizeof(EscapePacket));
}

void espnowSendBadgeEvent(const uint8_t* uid, uint8_t uidLen,
                          uint8_t r, uint8_t g, uint8_t b, bool useLed, uint8_t audioCueId) {
  memset(&txPkt, 0, sizeof(txPkt));
  txPkt.msgType = ESC_BADGE_EVENT;
  txPkt.r = r; txPkt.g = g; txPkt.b = b;
  txPkt.useLed = useLed;
  txPkt.audioCueId = audioCueId;
  txPkt.rfidLen = uidLen > 7 ? 7 : uidLen;
  memcpy(txPkt.rfidUid, uid, txPkt.rfidLen);
  send(&txPkt);
}

void espnowSendVerifyReq(uint8_t riddleId, uint8_t judge, const char* target, uint32_t timeoutMs) {
  memset(&txPkt, 0, sizeof(txPkt));
  txPkt.msgType = ESC_VERIFY_REQ;
  txPkt.id = riddleId;
  txPkt.judge = judge;
  txPkt.timeoutMs = timeoutMs;
  strncpy(txPkt.text, target, ESC_TEXT_LEN - 1);
  send(&txPkt);
}

void espnowSendEnrollReq(const char* name, uint32_t timeoutMs) {
  memset(&txPkt, 0, sizeof(txPkt));
  txPkt.msgType = ESC_ENROLL_REQ;
  txPkt.timeoutMs = timeoutMs;
  strncpy(txPkt.text, name, ESC_TEXT_LEN - 1);
  send(&txPkt);
}

void espnowSendRingCmd(uint8_t pattern, uint8_t r, uint8_t g, uint8_t b) {
  memset(&txPkt, 0, sizeof(txPkt));
  txPkt.msgType = ESC_RING_CMD;
  txPkt.ringPattern = pattern;
  txPkt.r = r; txPkt.g = g; txPkt.b = b;
  send(&txPkt);
}

bool espnowPollVerifyResult(EscapePacket* out) {
  if (!gotVerifyResult) return false;
  gotVerifyResult = false;
  memcpy(out, (const void*)&verifyResultPkt, sizeof(EscapePacket));
  return true;
}

bool espnowPollEnrollResult(EscapePacket* out) {
  if (!gotEnrollResult) return false;
  gotEnrollResult = false;
  memcpy(out, (const void*)&enrollResultPkt, sizeof(EscapePacket));
  return true;
}
