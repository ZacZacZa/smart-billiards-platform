/*
 * espnow_link.h — ESP-NOW link to the Camera Box (EscapePackets + DiagPacket rx)
 *
 * Init pattern from Stage 1A: STA mode, forced channel 1, broadcast peer.
 * Incoming box heartbeats (DiagPacket, 25 bytes) keep the CAM OK indicator;
 * incoming EscapePackets (54 bytes) feed verify/enroll results to the engine.
 */
#pragma once
#include <Arduino.h>
#include "escape_protocol.h"

// box link status
bool     espnowCamOnline();          // heartbeat seen in the last 3.5 s
uint16_t espnowCamTofMm();           // live ToF from box heartbeat

// senders (fire and forget; box ACKs results asynchronously)
void espnowSendBadgeEvent(const uint8_t* uid, uint8_t uidLen,
                          uint8_t r, uint8_t g, uint8_t b, bool useLed, uint8_t audioCueId);
void espnowSendVerifyReq(uint8_t riddleId, uint8_t judge, const char* target, uint32_t timeoutMs);
void espnowSendEnrollReq(const char* name, uint32_t timeoutMs);
void espnowSendRingCmd(uint8_t pattern, uint8_t r, uint8_t g, uint8_t b);

// receivers (false when nothing new since the last call)
bool espnowPollVerifyResult(EscapePacket* out);
bool espnowPollEnrollResult(EscapePacket* out);

void espnowInit();
