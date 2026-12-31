#include "rfid_scanner.h"
#include <Adafruit_PN532.h>

bool g_pn532Ok = false;

static Adafruit_PN532 nfc(-1, -1, &Wire);   // pure 4-wire I2C poll (as Stage 1A)
static HitRate    g_hitRate;
static RfidLockIn g_lockIn;
static uint8_t    g_lastUid[7];
static uint8_t    g_lastUidLen = 0;
static bool       g_locked = false;
static uint8_t    g_lockedUid[7];
static uint8_t    g_lockedUidLen = 0;

void rfidInit() {
  hitrateInit(&g_hitRate, RFID_WINDOW_MS);
  lockinReset(&g_lockIn);
  if (!g_pn532Ok) return;
  nfc.begin();
  uint32_t versiondata = nfc.getFirmwareVersion();
  if (!versiondata) {
    Serial.println("[ERR] PN532 not responding (check DIP: SEL0=ON, SEL1=OFF)");
    g_pn532Ok = false;
    return;
  }
  nfc.SAMConfig();
  nfc.setPassiveActivationRetries(0x02);   // short retries = non-blocking feel
  Serial.printf("[OK] PN532 firmware v%u.%u\n",
                (unsigned)((versiondata >> 16) & 0xFF),
                (unsigned)((versiondata >> 8) & 0xFF));
}

void rfidTick() {
  if (!g_pn532Ok) return;
  static uint32_t lastPoll = 0;
  uint32_t now = millis();
  if (now - lastPoll < RFID_POLL_MS) return;
  lastPoll = now;

  uint8_t uid[7];
  uint8_t uidLen = 0;
  bool hit = nfc.readPassiveTargetID(PN532_MIFARE_ISO14443A, uid, &uidLen, RFID_READ_TIMEOUT);
  if (hit) {
    hitrateAdd(&g_hitRate, now);
    memcpy(g_lastUid, uid, uidLen > 7 ? 7 : uidLen);
    g_lastUidLen = uidLen;
    if (lockinUpdate(&g_lockIn, uid, uidLen, now, RFID_LOCKIN_MS)) {
      if (!g_locked) {   // fire once per lock-in
        g_locked = true;
        memcpy(g_lockedUid, uid, uidLen > 7 ? 7 : uidLen);
        g_lockedUidLen = uidLen;
      }
    }
  } else {
    lockinUpdate(&g_lockIn, nullptr, 0, now, RFID_LOCKIN_MS);
  }
}

uint8_t rfidProximityTier() {
  if (!g_pn532Ok) return 0;
  return hitrateTier(&g_hitRate, millis());
}

bool rfidPollLockIn(uint8_t* uidOut, uint8_t* uidLenOut) {
  if (!g_locked) return false;
  g_locked = false;
  memcpy(uidOut, g_lockedUid, g_lockedUidLen);
  *uidLenOut = g_lockedUidLen;
  return true;
}

bool rfidLastUid(uint8_t* uidOut, uint8_t* uidLenOut) {
  if (!g_lastUidLen) return false;
  memcpy(uidOut, g_lastUid, g_lastUidLen);
  *uidLenOut = g_lastUidLen;
  return true;
}
