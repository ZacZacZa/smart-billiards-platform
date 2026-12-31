/*
 * input_mgr.h — 4x3 keypad + D1 button (debounce, Morse decode, hold timer)
 *
 * Call inputTick() every loop, then consume events:
 *   inputGetKey()          → keypad char or 0
 *   inputBtnPressed()      → true once per press
 *   inputBtnReleased()     → hold duration in ms (0 when not just released)
 *   inputBtnHeldMs()       → current hold time while pressed
 *   morse state via inputMorse() (feed release gap expiry from game loop)
 */
#pragma once
#include <Arduino.h>
#include "config.h"
#include "morse.h"

void inputInit();
void inputTick();

char     inputGetKey();          // consumes one queued key, 0 when empty
bool     inputBtnPressed();      // edge: consumed once
uint32_t inputBtnReleased();     // edge: hold duration on release, consumed once
uint32_t inputBtnHeldMs();       // 0 when not pressed

// morse decoder lives here; game loop calls these
MorseDecoder* inputMorse();
void          inputMorseTick();  // handles letter-gap expiry (call every loop)
