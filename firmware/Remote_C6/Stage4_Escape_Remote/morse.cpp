#include "morse.h"

// ITU Morse, letters then digits; index 0 = 'A', index 26 = '0'
static const char* const MORSE_TABLE[36] = {
  ".-",   "-...", "-.-.", "-..",  ".",    "..-.", "--.",  "....", "..",   // A-I
  ".---", "-.-",  ".-..", "--",   "-.",   "---",  ".--.", "--.-", ".-.",  // J-R
  "...",  "-",    "..-",  "...-", ".--",  "-..-", "-.--", "--..",         // S-Z
  "-----",".----","..---","...--","....-",".....","-....","--...","---..","----." // 0-9
};

const char* morseForChar(char c) {
  if (c >= 'a' && c <= 'z') c -= 32;
  if (c >= 'A' && c <= 'Z') return MORSE_TABLE[c - 'A'];
  if (c >= '0' && c <= '9') return MORSE_TABLE[26 + (c - '0')];
  return nullptr;
}

char morseToChar(const char* pattern) {
  for (uint8_t i = 0; i < 36; i++) {
    const char* t = MORSE_TABLE[i];
    uint8_t k = 0;
    while (t[k] && pattern[k] && t[k] == pattern[k]) k++;
    if (!t[k] && !pattern[k]) return i < 26 ? 'A' + i : '0' + (i - 26);
  }
  return 0;
}

void morseReset(MorseDecoder* d) {
  d->pattern[0] = 0;
  d->patternLen = 0;
  d->word[0] = 0;
  d->wordLen = 0;
}

void morsePress(MorseDecoder* d, uint32_t durationMs, uint32_t dotMaxMs) {
  if (d->patternLen >= MORSE_MAX_PATTERN) return;   // garbage, wait for flush
  d->pattern[d->patternLen++] = durationMs < dotMaxMs ? '.' : '-';
  d->pattern[d->patternLen] = 0;
}

char morseEndLetter(MorseDecoder* d) {
  char c = d->patternLen ? morseToChar(d->pattern) : 0;
  d->pattern[0] = 0;
  d->patternLen = 0;
  if (c && d->wordLen < MORSE_MAX_WORD) {
    d->word[d->wordLen++] = c;
    d->word[d->wordLen] = 0;
  }
  return c;
}
