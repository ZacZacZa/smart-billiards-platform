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

enum MsgType : uint8_t {
  MSG_STATE_HEARTBEAT = 1,
  MSG_TRIGGER_CAPTURE = 2,
  MSG_ACK             = 3
};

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
} DiagPacket;

static const uint8_t BROADCAST_MAC[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

static DiagPacket txPkt = {};
static uint32_t   lastHeartbeatMs = 0;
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
  if (len != sizeof(DiagPacket)) return;
  DiagPacket tmp;
  memcpy(&tmp, data, sizeof(DiagPacket));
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
    esp_now_send(BROADCAST_MAC, (const uint8_t*)&txPkt, sizeof(txPkt));
  }
}

void espNowTick() {
  // consume remote inputs → events
  if (gotRemotePkt) {
    gotRemotePkt = false;
    char detail[8] = "";
    if (remoteKey) {
      detail[0] = remoteKey;
      detail[1] = 0;
      remoteKey = 0;
      pushEvent("remote_key", detail);
    }
    if (remoteBtn) {
      remoteBtn = false;
      pushEvent("remote_button", "");
    }
  }
  espNowHeartbeat();
}
