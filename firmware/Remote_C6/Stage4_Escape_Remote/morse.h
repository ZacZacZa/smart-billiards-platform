/*
 * morse.h — Morse code tables + decoder (pure logic, no Arduino)
 *
 * Timing model (config.h values):
 *   press < MORSE_DOT_MAX_MS   → dot
 *   press >= MORSE_DOT_MAX_MS  → dash
 *   release gap > MORSE_CHAR_GAP_MS → letter boundary (morseEndLetter)
 *
 * Host-compilable: included by test/host_tests.cpp.
 */
#pragma once
#include <stdint.h>

#define MORSE_MAX_PATTERN 8     // longest Morse letter is 5 symbols, +slack
#define MORSE_MAX_WORD    16

// "." / "-" string for a character, or nullptr if it has no Morse code
const char* morseForChar(char c);

// letter/digit for a pattern like ".-", or 0 if invalid
char morseToChar(const char* pattern);

// ── DECODER (feed press durations; flush on letter gap) ──────────────────────
struct MorseDecoder {
  char    pattern[MORSE_MAX_PATTERN + 1];  // dots/dashes of the current letter
  uint8_t patternLen;
  char    word[MORSE_MAX_WORD + 1];        // accumulated decoded letters
  uint8_t wordLen;
};

void morseReset(MorseDecoder* d);

// call when a button press ends; durationMs decides dot vs dash
void morsePress(MorseDecoder* d, uint32_t durationMs, uint32_t dotMaxMs);

// call when the release gap exceeds the letter-gap threshold.
// returns the decoded letter (appended to word), or 0 for an invalid pattern
char morseEndLetter(MorseDecoder* d);
