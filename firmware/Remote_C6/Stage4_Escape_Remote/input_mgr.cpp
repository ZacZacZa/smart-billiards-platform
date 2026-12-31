#include "input_mgr.h"
#include <Keypad.h>

static const byte ROWS = 4, COLS = 3;
static char keyMap[ROWS][COLS] = {
  {'1', '2', '3'},
  {'4', '5', '6'},
  {'7', '8', '9'},
  {'*', '0', '#'},
};
static byte rowPins[ROWS] = {D2, D3, D6, D7};
static byte colPins[COLS] = {D8, D9, D10};
static Keypad keypad = Keypad(makeKeymap(keyMap), rowPins, colPins, ROWS, COLS);

static char    keyQueue[8];
static uint8_t keyQHead = 0, keyQTail = 0;

static bool     lastReading = HIGH, stableState = HIGH;
static uint32_t lastDebounceMs = 0;
static bool     pressedEdge = false;
static uint32_t releasedMs = 0;      // hold duration on release edge
static uint32_t pressStartMs = 0;

static MorseDecoder morse;
static uint32_t     releaseSinceMs = 0;
static bool         waitingGap = false;

void inputInit() {
  pinMode(PIN_BTN, INPUT_PULLUP);
  morseReset(&morse);
}

char inputGetKey() {
  if (keyQTail == keyQHead) return 0;
  char k = keyQueue[keyQTail];
  keyQTail = (keyQTail + 1) % sizeof(keyQueue);
  return k;
}

bool inputBtnPressed() {
  if (!pressedEdge) return false;
  pressedEdge = false;
  return true;
}

uint32_t inputBtnReleased() {
  uint32_t d = releasedMs;
  releasedMs = 0;
  return d;
}

uint32_t inputBtnHeldMs() {
  return stableState == LOW ? millis() - pressStartMs : 0;
}

MorseDecoder* inputMorse() { return &morse; }

void inputTick() {
  // keypad: Keypad lib is non-blocking
  char k = keypad.getKey();
  if (k) {
    uint8_t next = (keyQHead + 1) % sizeof(keyQueue);
    if (next != keyQTail) {
      keyQueue[keyQHead] = k;
      keyQHead = next;
    }
  }

  // D1 button: debounce + press/release edges + morse press feed
  bool reading = digitalRead(PIN_BTN);
  if (reading != lastReading) lastDebounceMs = millis();
  if ((millis() - lastDebounceMs) > BTN_DEBOUNCE_MS && reading != stableState) {
    stableState = reading;
    uint32_t now = millis();
    if (stableState == LOW) {
      pressedEdge = true;
      pressStartMs = now;
      waitingGap = false;
    } else {
      releasedMs = now - pressStartMs;
      morsePress(&morse, releasedMs, MORSE_DOT_MAX_MS);
      releaseSinceMs = now;
      waitingGap = true;
    }
  }
  lastReading = reading;
}

void inputMorseTick() {
  // letter boundary after MORSE_CHAR_GAP_MS of release silence
  if (waitingGap && (millis() - releaseSinceMs) > MORSE_CHAR_GAP_MS) {
    waitingGap = false;
    morseEndLetter(&morse);
  }
}
