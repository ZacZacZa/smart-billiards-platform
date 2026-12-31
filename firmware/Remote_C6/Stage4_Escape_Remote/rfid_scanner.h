/*
 * rfid_scanner.h — non-blocking PN532 poller + hit-rate + lock-in
 *
 * Wraps the pure logic in scan_logic.h with the Adafruit PN532 driver.
 * Call rfidTick() every loop; it polls at RFID_POLL_MS with a short read
 * timeout so keypad/button/OLED stay responsive.
 */
#pragma once
#include <Arduino.h>
#include "config.h"
#include "scan_logic.h"

extern bool g_pn532Ok;

void  rfidInit();
void  rfidTick();

// proximity tier for haptics/OLED: 0 none, 1 edge of range, 2 close
uint8_t rfidProximityTier();

// true once per locked-in badge (steady hold >= RFID_LOCKIN_MS)
bool  rfidPollLockIn(uint8_t* uidOut, uint8_t* uidLenOut);

// last UID seen (any poll, no lock-in) — used by the setup portal live-scan
bool  rfidLastUid(uint8_t* uidOut, uint8_t* uidLenOut);
