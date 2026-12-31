/*
 * oled_ui.h — SH1106 128x64 UI building blocks (U8g2, full-buffer)
 *
 * Game engine composes screens from these helpers and calls oledFlush().
 * Layout: status bar at top (y 0-11), content below.
 */
#pragma once
#include <Arduino.h>

extern bool g_oledOk;

void oledInit();
void oledBeginFrame();
void oledFlush();

// status bar: "ESC 3/6 CAM OK 02:31" + separator line
void oledStatusBar(const char* mode, int8_t found, int8_t total,
                   bool camOnline, uint32_t elapsedSec);

// word-wrapped text starting at y, returns lines drawn (max 4)
uint8_t oledWrappedText(const char* text, uint8_t startY, uint8_t maxLines = 4);

void oledProximityBar(uint8_t tier);          // bar at y 55: none/edge/close
void oledInputEcho(uint8_t y, const char* label, const char* buf);
void oledCenterLine(uint8_t y, const char* text);
void oledSmallLine(uint8_t y, const char* text);  // 5x8 font, ~25 chars
