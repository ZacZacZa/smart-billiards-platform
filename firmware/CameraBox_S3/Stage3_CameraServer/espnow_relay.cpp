/*
 * espnow_relay.cpp — ESP-NOW link to the Remote (XIAO ESP32-C6)
 *
 * Keeps the Stage 1C DiagPacket struct for compatibility with the Stage 1A
 * Remote sketch. Remote keypresses/button presses become events for
 * GET /events; camera box heartbeats carry score/state count so a future
 * Stage 3 Remote sketch can render them on its OLED.
 *
 * NOTE: ESP-NOW coexists with the WiFi SoftAP on AP_CHANNEL (1). A Stage 3
 * Remote sketch should switch from STA channel-scan to channel 1 to match.
 */
#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include "shared.h"
#include "escape_protocol.h"
#include "score_logic.h"

enum MsgType : uint8_t {
  MSG_STATE_HEARTBEAT = 1,
  MSG_TRIGGER_CAPTURE = 2,
  MSG_ACK             = 3
};

// DiagPacket: the Stage 1C layout (25 bytes) grew p1/p2/gameElapsedSec for the
// Stage 3 Remote scoreboard (31 bytes). New fields are APPENDED, so the legacy
// layout is a strict prefix and old Remotes keep working (keys still land as
// events); the receiver accepts both sizes. Still well clear of EscapePacket
// (54 bytes), which is how receivers tell the families apart.
typedef struct __attribute__((packed)) {
  uint8_t  senderRole;   // 1 = Remote, 2 = Camera Box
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
  // ── Stage 3 additions (scoreboard heartbeat) ──
  uint16_t p1;
  uint16_t p2;
  uint16_t gameElapsedSec;   // 0 when no game is active
} DiagPacket;

#define LEGACY_DIAG_LEN 25   // Stage 1C DiagPacket without the score fields
static_assert(sizeof(DiagPacket) != sizeof(EscapePacket),
              "DiagPacket and EscapePacket must stay distinguishable by length");

static const uint8_t BROADCAST_MAC[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

static DiagPacket txPkt = {};
static uint32_t   lastHeartbeatMs = 0;
static ScoreUndo  s_scoreUndo = {};
static volatile bool     gotRemotePkt = false;
static volatile char     remoteKey = 0;
static volatile bool     remoteBtn = false;
static volatile uint32_t lastRemoteRxMs = 0;

#if defined(ESP_ARDUINO_VERSION) && (ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 0, 0))
static void onDataRecv(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
#else
static void onDataRecv(const uint8_t* mac, const uint8_t* data, int len) {
#endif
  // escape packets (54 bytes) route to the companion-mode handler;
  // diag packets (21 bytes) keep the original behavior. Never both.
  if (len == sizeof(EscapePacket)) {
    EscapePacket tmp;
    memcpy(&tmp, data, sizeof(EscapePacket));
    if (tmp.senderRole == 1) {
      lastRemoteRxMs = millis();
      escapeOnPacket(&tmp);   // queues only, never blocks
    }
    return;
  }
  if (len != sizeof(DiagPacket) && len != LEGACY_DIAG_LEN) return;
  DiagPacket tmp = {};
  memcpy(&tmp, data, len < (int)sizeof(DiagPacket) ? len : (int)sizeof(DiagPacket));
  if (tmp.senderRole != 1) return;  // only the Remote
  lastRemoteRxMs = millis();
  gotRemotePkt = true;
  if (tmp.lastKey)    remoteKey = tmp.lastKey;
  if (tmp.btnPressed) remoteBtn = true;
}

void initEspNow() {
  // AP is already up (WIFI_AP mode) — ESP-NOW rides the AP channel
  if (esp_now_init() != ESP_OK) {
    Serial.println("[WARN] ESP-NOW init failed");
    return;
  }
  esp_now_register_recv_cb(onDataRecv);
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, BROADCAST_MAC, 6);
  peer.channel = AP_CHANNEL;
  peer.encrypt = false;
  esp_now_add_peer(&peer);
  Serial.println("[OK] ESP-NOW ready (broadcast, channel "  "1)");
}

// heartbeat with score/state count — called by espNowTick (billiards) and by
// escapeTick (companion, so the Remote keeps showing CAM OK there too)
void espNowHeartbeat() {
  if (millis() - lastHeartbeatMs <= 2000) return;
  lastHeartbeatMs = millis();
  SharedState s;
  if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(10)) == pdTRUE) {
    s = g_state;
    xSemaphoreGive(stateMux);
    txPkt.senderRole = 2;
    txPkt.msgType    = MSG_STATE_HEARTBEAT;
    txPkt.seqId++;
    txPkt.tofDistMm  = s.liveDistMm;
    txPkt.pitchDeg10 = (int16_t)(s.tiltDeg * 10.0f);
    txPkt.rollDeg10  = 0;
    txPkt.hwFlags    = (s.gameActive ? 0x10 : 0) | (s.mountOk ? 0x04 : 0);
    txPkt.shotCount  = s.statesCaptured;
    txPkt.p1         = s.p1;
    txPkt.p2         = s.p2;
    txPkt.gameElapsedSec = s.gameActive
        ? (uint16_t)min((uint32_t)65535, (millis() - s.gameStartMs) / 1000) : 0;
    esp_now_send(BROADCAST_MAC, (const uint8_t*)&txPkt, sizeof(txPkt));
  }
}

void espNowTick() {
  // consume remote inputs → events (+ score bumps during an active game)
  if (gotRemotePkt) {
    gotRemotePkt = false;
    if (remoteKey) {
      char k = remoteKey;
      remoteKey = 0;
      bool handled = false;
      if (scoreIsScoreKey(k)) {
        // apply to the game score on the box itself: works with no phone
        bool changed = false;
        uint16_t p1 = 0, p2 = 0;
        if (xSemaphoreTake(stateMux, pdMS_TO_TICKS(10)) == pdTRUE) {
          if (g_state.gameActive) {
            changed = scoreApplyKey(&g_state.p1, &g_state.p2, k, &s_scoreUndo);
            p1 = g_state.p1;
            p2 = g_state.p2;
          }
          xSemaphoreGive(stateMux);
        }
        if (changed) {
          char detail[24];
          snprintf(detail, sizeof(detail), "p1:%u,p2:%u", p1, p2);
          pushEvent("score", detail);
          lastHeartbeatMs = 0;      // force the next heartbeat out now
          handled = true;
        }
      }
      if (!handled) {
        char detail[2] = { k, 0 };
        pushEvent("remote_key", detail);
      }
    }
    if (remoteBtn) {
      remoteBtn = false;
      pushEvent("remote_button", "");
    }
  }
  espNowHeartbeat();
}
