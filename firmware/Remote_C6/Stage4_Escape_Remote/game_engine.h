/*
 * game_engine.h — top-level state machine
 *
 * Modes:
 *   ENG_BILLIARDS  default passthrough HUD; * then 1 → escape; *#99 → setup
 *   ENG_ESCAPE     walks the scenario deck stage by stage
 *   ENG_SETUP      SoftAP setup portal (see setup_portal.h)
 *
 * The engine reads inputs (input_mgr, rfid_scanner, espnow_link) and drives
 * outputs (haptics via haptics_core, OLED via oled_ui, box via espnow_link).
 */
#pragma once
#include <Arduino.h>
#include "scenario.h"

enum EngineMode : uint8_t { ENG_BILLIARDS, ENG_ESCAPE, ENG_SETUP };

void       engineBegin(EngineMode mode);
void       engineTick();
EngineMode engineMode();
void       engineEnterEscape();
void       engineEnterSetup();
void       engineResetProgress();

// progress snapshot for the OLED / portal
uint8_t    engineStageIndex();
uint8_t    engineStageCount();
uint32_t   engineFoundMask();      // bit per registered badge index
