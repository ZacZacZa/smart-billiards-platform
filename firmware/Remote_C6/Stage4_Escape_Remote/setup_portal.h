/*
 * setup_portal.h — Game Master configuration portal (Setup Mode)
 *
 * The Remote starts a WiFi hotspot (EscapeRemote-Setup) and serves a page at
 * 192.168.4.1 for registering badges, editing the scenario deck, enrolling
 * objects on the Camera Box (via ESP-NOW), and game settings.
 *
 * Enter: hold D1 at boot, or type *#99 on the keypad in billiards mode.
 * Exit:  hold D1 ~3 s (restarts the Remote).
 */
#pragma once
#include <Arduino.h>

void portalBegin();   // SoftAP + web server + OLED info screen
void portalTick();    // call every loop while in ENG_SETUP
