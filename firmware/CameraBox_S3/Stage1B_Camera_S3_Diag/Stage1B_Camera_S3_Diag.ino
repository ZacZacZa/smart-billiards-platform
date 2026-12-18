/*
 * Stage 1B + 1C  Hardware Diagnostic  —  Camera Box (Seeed Studio XIAO ESP32-S3 Sense)
 *
 * Tests: I2C Scan (0x3C SH1106 OLED, 0x68 MPU6050, 0x29 VL53L1X),
 *        12-LED WS2812B ring (D3), 32 GB FAT32 MicroSD (CS=GPIO21, D8-D10 untouched),
 *        OV5640 160° camera → OPI PSRAM → SD, PDM Mic (GPIO42/41) → WAV → SD,
 *        MAX98357A I2S amp (D0/D1/D2), push-button (D7), and Channel-1 ESP-NOW.
 *
 * ADDED: Adaptive OLED orientation — reads MPU6050 gravity vector every 500 ms and
 *        rotates the SH1106 display so text stays upright regardless of box mounting angle.
 *
 * ── ARDUINO IDE SETTINGS ────────────────────────────────────────────────────────
 *  Board Package : esp32 by Espressif Systems v3.0.4 or newer
 *  Board         : XIAO_ESP32S3
 *  PSRAM         : OPI PSRAM   ← MANDATORY for UXGA framebuffers + WAV buffers
 *  Flash Size    : 8MB (64Mb)
 *  USB CDC On Boot: Enabled
 *
 * ── REQUIRED LIBRARIES (Arduino Library Manager) ────────────────────────────────
 *  • U8g2              by olikraus          (search: "U8g2")
 *  • Adafruit MPU6050  by Adafruit          (search: "Adafruit MPU6050")
 *  • Adafruit Unified Sensor               (dependency — install if prompted)
 *  • VL53L1X           by Pololu           (search: "VL53L1X")
 *  • Adafruit NeoPixel by Adafruit         (search: "Adafruit NeoPixel")
 *
 * ── HARDWARE PREP ─────────────────────────────────────────────────────────────
 *  • Format MicroSD (32 GB) as FAT32 before inserting
 *  • Peel protective film off VL53L1X optical window before closing box
 *  • Leave D8, D9, D10 completely unconnected (Sense MicroSD SPI bus)
 *  • NEVER connect MAX98357A speaker leads to GND (BTL output)
 * ─────────────────────────────────────────────────────────────────────────────────
 */

#include <Arduino.h>
#include <Wire.h>
#include <SPI.h>
#include <FS.h>
#include <SD.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <esp_camera.h>
#include <ESP_I2S.h>
#include <U8g2lib.h>
#include <Adafruit_MPU6050.h>
#include <Adafruit_Sensor.h>
#include <VL53L1X.h>
#include <Adafruit_NeoPixel.h>
#include <math.h>

// ── EXTERNAL PIN DEFINITIONS (XIAO ESP32-S3 Sense) ───────────────────────────
const uint8_t PIN_I2S_BCLK = D0;  // MAX98357A Bit Clock
const uint8_t PIN_I2S_LRC  = D1;  // MAX98357A Word Select / LR Clock
const uint8_t PIN_I2S_DOUT = D2;  // MAX98357A Serial Data In
const uint8_t PIN_NEOPIXEL = D3;  // WS2812B 12-LED Ring DIN (direct, no resistor)
const uint8_t PIN_I2C_SDA  = D4;  // Shared I2C Data  (OLED 0x3C, MPU 0x68, ToF 0x29)
const uint8_t PIN_I2C_SCL  = D5;  // Shared I2C Clock (400 kHz)
// D6 = intentionally free (spare digital / UART TX)
const uint8_t PIN_BTN      = D7;  // Momentary button → GND (INPUT_PULLUP)
// D8 (SCK), D9 (MISO), D10 (MOSI) = RESERVED for internal MicroSD — DO NOT WIRE

// ── INTERNAL SENSE EXPANSION BOARD PINS ──────────────────────────────────────
const uint8_t PIN_SD_CS   = 21;
const int8_t  PIN_PDM_CLK = 42;
const int8_t  PIN_PDM_DIN = 41;

// OV5640 DVP camera pin map (Sense B2B connector — do not change)
#define PWDN_GPIO_NUM     -1
#define RESET_GPIO_NUM    -1
#define XCLK_GPIO_NUM     10
#define SIOD_GPIO_NUM     40
#define SIOC_GPIO_NUM     39
#define Y9_GPIO_NUM       48
#define Y8_GPIO_NUM       11
#define Y7_GPIO_NUM       12
#define Y6_GPIO_NUM       14
#define Y5_GPIO_NUM       16
#define Y4_GPIO_NUM       18
#define Y3_GPIO_NUM       17
#define Y2_GPIO_NUM       15
#define VSYNC_GPIO_NUM    38
#define HREF_GPIO_NUM     47
#define PCLK_GPIO_NUM     13

// ── PERIPHERAL INSTANCES ──────────────────────────────────────────────────────
const uint16_t NUM_LEDS     = 12;
const uint8_t  SAFE_LED_BRI = 55;    // 40–80 / 255 for thermal & LiPo efficiency
const uint32_t AUDIO_SR_HZ  = 16000;

// Initial rotation is U8G2_R0. detectAndApplyOrientation() updates this at runtime.
U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE);
Adafruit_MPU6050   mpu;
VL53L1X            tofSensor;
Adafruit_NeoPixel  strip(NUM_LEDS, PIN_NEOPIXEL, NEO_GRB + NEO_KHZ800);

I2SClass i2sMic;  // Initialized first  → claims I2S0 (hardware PDM RX)
I2SClass i2sAmp;  // Initialized second → claims I2S1 (Standard I2S TX)

// ── SHARED ESP-NOW PACKET (must match Remote sketch exactly) ──────────────────
enum MsgType : uint8_t {
  MSG_STATE_HEARTBEAT = 1,
  MSG_TRIGGER_CAPTURE = 2,
  MSG_ACK             = 3
};

const uint8_t FLAG_OLED_OK   = 0x01;
const uint8_t FLAG_RFID_OK   = 0x02;
const uint8_t FLAG_MPU_OK    = 0x04;
const uint8_t FLAG_TOF_OK    = 0x08;
const uint8_t FLAG_SD_OK     = 0x10;
const uint8_t FLAG_CAM_OK    = 0x20;
const uint8_t FLAG_AUDIO_OK  = 0x40;

typedef struct __attribute__((packed)) {
  uint8_t  senderRole;
  uint8_t  msgType;
  uint32_t seqId;
  char     lastKey;
  bool     btnPressed;
  uint8_t  rfidUid[7];
  uint8_t  rfidLen;
  uint16_t tofDistMm;
  int16_t  pitchDeg10;
  int16_t  rollDeg10;
  uint8_t  hwFlags;
  uint16_t shotCount;
} DiagPacket;

const uint8_t BROADCAST_MAC[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
const uint8_t ESPNOW_CHANNEL   = 1;

DiagPacket txPkt = {};
volatile DiagPacket rxRemPkt       = {};
volatile bool gotRemotePkt         = false;
volatile bool remoteCaptureReq     = false;
volatile bool pendingAckReply      = false;
volatile uint32_t lastRemRxMs      = 0;

// ── HARDWARE HEALTH & SENSOR STATE ───────────────────────────────────────────
bool oledOk = false, mpuOk = false, tofOk = false;
bool sdOk   = false, camOk = false, micOk = false, ampOk = false;

uint16_t liveDistMm   = 0;
float    livePitchDeg = 0.0f;
float    liveRollDeg  = 0.0f;
uint16_t savedShots   = 0;
uint32_t greenFlashUntilMs = 0;

bool lastBtnReading = HIGH;
bool stableBtnState = HIGH;
uint32_t lastDebounceMs = 0;

// ── ADAPTIVE OLED ORIENTATION ─────────────────────────────────────────────────
// Reads gravity vector from MPU6050 and rotates the SH1106 display to match.
//
// MPU6050 axes (PCB flat, parallel to Face 1/2):
//   Z (az): perpendicular to PCB — az < 0 when Face 1 (camera) points down (normal use)
//   X (ax): along 100 mm dimension — ax > 0 when Face 5 (OLED end) points down
//   Y (ay): along 68 mm dimension  — ay > 0 when Face 4 (button side) points down
//
// Rotation mapping:
//   Face 1 down  (az < −0.75g) : U8G2_R0  — normal mounted use, camera toward table
//   Face 2 down  (az > +0.75g) : U8G2_R2  — box upside-down
//   Face 5 down  (ax > +0.75g) : U8G2_R3  — standing on OLED end
//   Face 6 down  (ax < −0.75g) : U8G2_R1  — standing on clamp end
//   Face 3 down  (ay < −0.75g) : U8G2_R1  — on speaker side
//   Face 4 down  (ay > +0.75g) : U8G2_R3  — on button side

static uint8_t currentOledRotation = 0;  // 0=R0, 1=R1, 2=R2, 3=R3

uint8_t computeRotationFromGravity(float ax, float ay, float az) {
  float absX = fabsf(ax);
  float absY = fabsf(ay);
  float absZ = fabsf(az);
  const float THRESHOLD = 0.75f;

  if (absZ >= absX && absZ >= absY && absZ >= THRESHOLD) {
    return (az < 0.0f) ? 0 : 2;  // Face 1 down → R0, Face 2 down → R2
  }
  if (absX >= absY && absX >= THRESHOLD) {
    return (ax > 0.0f) ? 3 : 1;  // Face 5 down → R3, Face 6 down → R1
  }
  if (absY >= THRESHOLD) {
    return (ay > 0.0f) ? 3 : 1;  // Face 4 down → R3, Face 3 down → R1
  }
  return currentOledRotation;  // No dominant axis — keep current
}

void reinitOledWithRotation(uint8_t rot) {
  // U8g2 rotation constants array
  static const uint8_t rotMap[4] = {0, 1, 2, 3};
  (void)rotMap;
  switch (rot) {
    case 0: { U8G2_SH1106_128X64_NONAME_F_HW_I2C d(U8G2_R0, U8X8_PIN_NONE); u8g2 = d; } break;
    case 1: { U8G2_SH1106_128X64_NONAME_F_HW_I2C d(U8G2_R1, U8X8_PIN_NONE); u8g2 = d; } break;
    case 2: { U8G2_SH1106_128X64_NONAME_F_HW_I2C d(U8G2_R2, U8X8_PIN_NONE); u8g2 = d; } break;
    case 3: { U8G2_SH1106_128X64_NONAME_F_HW_I2C d(U8G2_R3, U8X8_PIN_NONE); u8g2 = d; } break;
  }
  u8g2.begin();
  currentOledRotation = rot;
}

void detectAndApplyOrientation() {
  if (!mpuOk) return;

  sensors_event_t a, g, temp;
  mpu.getEvent(&a, &g, &temp);

  float ax = a.acceleration.x / 9.81f;
  float ay = a.acceleration.y / 9.81f;
  float az = a.acceleration.z / 9.81f;

  uint8_t newRot = computeRotationFromGravity(ax, ay, az);

  if (newRot != currentOledRotation) {
    Serial.printf("[ORIENT] Rotation change %u → %u (ax=%.2f ay=%.2f az=%.2f)\n",
                  currentOledRotation, newRot, ax, ay, az);
    reinitOledWithRotation(newRot);
  }
}

// ── PROCEDURAL SINE CHIME (MAX98357A) ────────────────────────────────────────
void playToneHz(float freqHz, uint16_t durationMs, int16_t amplitude = 7000) {
  if (!ampOk) return;
  const size_t CHUNK = 128;
  int16_t buf[CHUNK];
  uint32_t totalSamples = (AUDIO_SR_HZ * durationMs) / 1000;
  uint32_t generated    = 0;

  while (generated < totalSamples) {
    size_t n = min((uint32_t)CHUNK, totalSamples - generated);
    for (size_t i = 0; i < n; i++) {
      float phase = 2.0f * PI * freqHz * (float)(generated + i) / (float)AUDIO_SR_HZ;
      buf[i] = (int16_t)(sinf(phase) * amplitude);
    }
    i2sAmp.write((uint8_t*)buf, n * sizeof(int16_t));
    generated += n;
  }
}

// ── ESP-NOW CALLBACKS ─────────────────────────────────────────────────────────
#if defined(ESP_ARDUINO_VERSION) && (ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 3, 0))
void onDataSent(const wifi_tx_info_t *info, esp_now_send_status_t status) {
#else
void onDataSent(const uint8_t *mac_addr, esp_now_send_status_t status) {
#endif
  (void)status;
}

#if defined(ESP_ARDUINO_VERSION) && (ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 0, 0))
void onDataRecv(const esp_now_recv_info_t *info, const uint8_t *incomingData, int len) {
#else
void onDataRecv(const uint8_t *mac, const uint8_t *incomingData, int len) {
#endif
  if (len == sizeof(DiagPacket)) {
    DiagPacket tmp;
    memcpy(&tmp, incomingData, sizeof(DiagPacket));
    if (tmp.senderRole == 1) {   // From Remote (C6)
      memcpy((void*)&rxRemPkt, &tmp, sizeof(DiagPacket));
      lastRemRxMs     = millis();
      gotRemotePkt    = true;
      pendingAckReply = true;
      if (tmp.msgType == MSG_TRIGGER_CAPTURE) {
        remoteCaptureReq = true;
      }
    }
  }
}

uint8_t buildHwFlags() {
  return (oledOk ? FLAG_OLED_OK : 0) |
         (mpuOk  ? FLAG_MPU_OK  : 0) |
         (tofOk  ? FLAG_TOF_OK  : 0) |
         (sdOk   ? FLAG_SD_OK   : 0) |
         (camOk  ? FLAG_CAM_OK  : 0) |
         ((micOk && ampOk) ? FLAG_AUDIO_OK : 0);
}

void sendCamPacket(uint8_t type) {
  txPkt.senderRole = 2;
  txPkt.msgType    = type;
  txPkt.seqId++;
  txPkt.tofDistMm  = liveDistMm;
  txPkt.pitchDeg10 = (int16_t)(livePitchDeg * 10.0f);
  txPkt.rollDeg10  = (int16_t)(liveRollDeg  * 10.0f);
  txPkt.hwFlags    = buildHwFlags();
  txPkt.shotCount  = savedShots;
  esp_now_send(BROADCAST_MAC, (const uint8_t*)&txPkt, sizeof(txPkt));
}

// ── HARDWARE INITIALIZERS ─────────────────────────────────────────────────────
void scanI2CBus() {
  Serial.println("\n--- Scanning Camera Box I2C Bus (D4=SDA, D5=SCL) ---");
  for (uint8_t addr = 0x08; addr < 0x78; addr++) {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() == 0) {
      Serial.printf("  [OK] Found I2C device at 0x%02X", addr);
      if (addr == 0x3C) { Serial.print(" (SH1106 1.3\" OLED)");    oledOk = true; }
      if (addr == 0x68) { Serial.print(" (MPU6050 6-Axis IMU)");   mpuOk  = true; }
      if (addr == 0x29) { Serial.print(" (VL53L1X 4m Laser ToF)"); tofOk  = true; }
      Serial.println();
    }
  }
  if (!oledOk) Serial.println("  [WARN] OLED 0x3C not detected!");
  if (!mpuOk)  Serial.println("  [WARN] MPU6050 0x68 not detected!");
  if (!tofOk)  Serial.println("  [WARN] VL53L1X 0x29 not detected — check optical window!");
}

bool initCameraOV5640() {
  camera_config_t config = {};
  config.ledc_channel  = LEDC_CHANNEL_0;
  config.ledc_timer    = LEDC_TIMER_0;
  config.pin_d0        = Y2_GPIO_NUM;
  config.pin_d1        = Y3_GPIO_NUM;
  config.pin_d2        = Y4_GPIO_NUM;
  config.pin_d3        = Y5_GPIO_NUM;
  config.pin_d4        = Y6_GPIO_NUM;
  config.pin_d5        = Y7_GPIO_NUM;
  config.pin_d6        = Y8_GPIO_NUM;
  config.pin_d7        = Y9_GPIO_NUM;
  config.pin_xclk      = XCLK_GPIO_NUM;
  config.pin_pclk      = PCLK_GPIO_NUM;
  config.pin_vsync     = VSYNC_GPIO_NUM;
  config.pin_href      = HREF_GPIO_NUM;
  config.pin_sccb_sda  = SIOD_GPIO_NUM;
  config.pin_sccb_scl  = SIOC_GPIO_NUM;
  config.pin_pwdn      = PWDN_GPIO_NUM;
  config.pin_reset     = RESET_GPIO_NUM;
  config.xclk_freq_hz  = 20000000;
  config.pixel_format  = PIXFORMAT_JPEG;
  config.grab_mode     = CAMERA_GRAB_LATEST;

  if (psramFound()) {
    config.frame_size   = FRAMESIZE_UXGA;  // 1600×1200 (can raise to QSXGA for 5 MP)
    config.jpeg_quality = 10;
    config.fb_count     = 2;
    config.fb_location  = CAMERA_FB_IN_PSRAM;
  } else {
    Serial.println("  [WARN] OPI PSRAM not enabled — Tools → PSRAM → OPI PSRAM. Falling back to SVGA.");
    config.frame_size   = FRAMESIZE_SVGA;
    config.jpeg_quality = 14;
    config.fb_count     = 1;
    config.fb_location  = CAMERA_FB_IN_DRAM;
  }

  if (esp_camera_init(&config) != ESP_OK) {
    Serial.println("  [ERR] Camera init failed — check ~21 mm OV5640 ribbon latch.");
    return false;
  }
  sensor_t *s = esp_camera_sensor_get();
  Serial.printf("  [OK] Camera initialized (Sensor PID: 0x%04X)\n", s ? s->id.PID : 0);
  return true;
}

bool initMicroSD() {
  // Explicitly configure SPI with internal Sense board pins before mounting SD
  SPI.begin(D8, D9, D10, PIN_SD_CS);
  if (!SD.begin(PIN_SD_CS, SPI, 4000000)) {
    Serial.println("  [WARN] MicroSD mount failed — ensure FAT32 32 GB card inserted.");
    return false;
  }
  if (SD.cardType() == CARD_NONE) return false;

  uint64_t sizeMB = SD.cardSize() / (1024ULL * 1024ULL);
  Serial.printf("  [OK] MicroSD mounted (%llu MB)\n", sizeMB);

  // Write a boot record for verification
  File f = SD.open("/diag_boot.txt", FILE_APPEND);
  if (f) {
    f.printf("Boot OK at %lu ms | PSRAM: %u bytes\n",
             (unsigned long)millis(), ESP.getPsramSize());
    f.close();
  }

  // Create SD folder structure for later stages
  SD.mkdir("/models");
  SD.mkdir("/audio");
  SD.mkdir("/shots");
  SD.mkdir("/logs");
  return true;
}

void initDualAudioI2S() {
  // 1. PDM Microphone FIRST → claims I2S0 (hardware PDM RX controller)
  i2sMic.setPinsPdmRx(PIN_PDM_CLK, PIN_PDM_DIN);
  if (i2sMic.begin(I2S_MODE_PDM_RX, AUDIO_SR_HZ, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO)) {
    micOk = true;
    Serial.println("  [OK] Sense PDM Microphone initialized on I2S0 (16 kHz)");
  } else {
    Serial.println("  [ERR] PDM Microphone init failed!");
  }

  // 2. MAX98357A Amplifier SECOND → claims I2S1 (Standard I2S TX)
  i2sAmp.setPins(PIN_I2S_BCLK, PIN_I2S_LRC, PIN_I2S_DOUT);
  if (i2sAmp.begin(I2S_MODE_STD, AUDIO_SR_HZ, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO)) {
    ampOk = true;
    Serial.println("  [OK] MAX98357A Amplifier initialized on I2S1 (D0/D1/D2)");
    // Boot chime: two ascending tones confirm speaker + amp are wired correctly
    playToneHz(880.0f,   90);
    delay(30);
    playToneHz(1318.5f, 120);
  } else {
    Serial.println("  [ERR] MAX98357A I2S init failed!");
  }
}

void initEspNow() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  esp_wifi_set_promiscuous(true);
  esp_wifi_set_channel(ESPNOW_CHANNEL, WIFI_SECOND_CHAN_NONE);
  esp_wifi_set_promiscuous(false);

  Serial.print("Camera S3 Wi-Fi STA MAC: ");
  Serial.println(WiFi.macAddress());

  if (esp_now_init() != ESP_OK) {
    Serial.println("  [ERR] ESP-NOW init failed!");
    return;
  }
  esp_now_register_send_cb(onDataSent);
  esp_now_register_recv_cb(onDataRecv);

  esp_now_peer_info_t peerInfo = {};
  memcpy(peerInfo.peer_addr, BROADCAST_MAC, 6);
  peerInfo.channel = ESPNOW_CHANNEL;
  peerInfo.encrypt = false;
  esp_now_add_peer(&peerInfo);
}

// ── FULL SNAPSHOT + MIC RECORD + SPEAKER PLAYBACK TEST ───────────────────────
void runCaptureAndAudioTest() {
  Serial.println("\n>>> RUNNING OV5640 SNAPSHOT + 2 s PDM MIC → SPEAKER TEST <<<");
  playToneHz(1046.5f, 70);

  // Neutral-white illumination while capturing
  strip.fill(strip.Color(SAFE_LED_BRI, SAFE_LED_BRI, SAFE_LED_BRI));
  strip.show();
  delay(80);

  // Capture OV5640 JPEG frame into PSRAM, write to SD
  if (camOk) {
    camera_fb_t *fb = esp_camera_fb_get();
    if (fb) {
      savedShots++;
      Serial.printf("  [CAM] Captured %u×%u JPEG (%u bytes)\n",
                    fb->width, fb->height, (unsigned)fb->len);
      if (sdOk) {
        char imgPath[28];
        snprintf(imgPath, sizeof(imgPath), "/shots/shot_%03u.jpg", savedShots);
        File imgFile = SD.open(imgPath, FILE_WRITE);
        if (imgFile) {
          imgFile.write(fb->buf, fb->len);
          imgFile.close();
          Serial.printf("  [SD] Saved %s\n", imgPath);
        }
      }
      esp_camera_fb_return(fb);
    } else {
      Serial.println("  [ERR] esp_camera_fb_get() returned NULL!");
    }
  }

  // Record 2 seconds of 16 kHz WAV from onboard PDM Mic, then play back on speaker
  if (micOk) {
    strip.fill(strip.Color(SAFE_LED_BRI, 0, 0));  // Red ring = recording
    strip.show();

    size_t wavSize = 0;
    Serial.println("  [MIC] Recording 2 seconds — speak now...");
    uint8_t *wavBuf = i2sMic.recordWAV(2, &wavSize);
    if (wavBuf && wavSize > 44) {
      // Apply 4× software gain to 16-bit PCM payload (past 44-byte WAV header)
      int16_t *pcm       = (int16_t*)(wavBuf + 44);
      size_t sampleCount = (wavSize - 44) / sizeof(int16_t);
      for (size_t i = 0; i < sampleCount; i++) {
        int32_t boosted = (int32_t)pcm[i] * 4;
        if (boosted >  32767) boosted =  32767;
        if (boosted < -32768) boosted = -32768;
        pcm[i] = (int16_t)boosted;
      }

      if (sdOk) {
        char wavPath[28];
        snprintf(wavPath, sizeof(wavPath), "/audio/mic_%03u.wav", savedShots);
        File wavFile = SD.open(wavPath, FILE_WRITE);
        if (wavFile) {
          wavFile.write(wavBuf, wavSize);
          wavFile.close();
          Serial.printf("  [SD] Saved %s (%u bytes)\n", wavPath, (unsigned)wavSize);
        }
      }

      if (ampOk) {
        strip.fill(strip.Color(0, 0, SAFE_LED_BRI));  // Blue ring = playing back
        strip.show();
        Serial.println("  [AMP] Playing recorded clip on 2 W speaker...");
        i2sAmp.write(wavBuf + 44, wavSize - 44);  // Skip WAV header, send PCM to amp
      }
      free(wavBuf);
    }
  }

  playToneHz(1568.0f, 90);
  sendCamPacket(MSG_ACK);
}

// ── SENSOR + LED UPDATE (called every 50 ms) ──────────────────────────────────
void updateSensorsAndLeds() {
  if (tofOk && tofSensor.dataReady()) {
    liveDistMm = tofSensor.read(false);
  }

  if (mpuOk) {
    sensors_event_t a, g, temp;
    mpu.getEvent(&a, &g, &temp);
    liveRollDeg  = atan2f(a.acceleration.y, a.acceleration.z) * 57.29578f;
    livePitchDeg = atan2f(-a.acceleration.x,
                          sqrtf(a.acceleration.y * a.acceleration.y +
                                a.acceleration.z * a.acceleration.z)) * 57.29578f;
  }

  // LED ring animation (green flash when Remote packet received, rainbow otherwise)
  if ((int32_t)(millis() - greenFlashUntilMs) < 0) {
    strip.fill(strip.Color(0, SAFE_LED_BRI, 15));
  } else {
    static uint16_t baseHue = 0;
    baseHue += 256;
    for (uint16_t i = 0; i < NUM_LEDS; i++) {
      uint16_t pixelHue = baseHue + (i * 65536L / NUM_LEDS);
      strip.setPixelColor(i, strip.gamma32(strip.ColorHSV(pixelHue, 255, SAFE_LED_BRI)));
    }
  }
  strip.show();
}

// ── OLED HUD ──────────────────────────────────────────────────────────────────
void drawCameraHud() {
  if (!oledOk) return;
  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_6x10_tf);

  char line[32];
  // Rotation indicator icon (top-right, 1 char)
  const char* rotIcons[] = {"[0]", "[R]", "[U]", "[L]"};
  snprintf(line, sizeof(line), "CAM:%c SD:%c IMU:%c ToF:%c %s",
           camOk ? 'Y' : 'N', sdOk ? 'Y' : 'N',
           mpuOk ? 'Y' : 'N', tofOk ? 'Y' : 'N',
           rotIcons[currentOledRotation]);
  u8g2.drawStr(0, 9, line);
  u8g2.drawHLine(0, 11, 128);

  snprintf(line, sizeof(line), "Laser ToF: %4u mm", liveDistMm);
  u8g2.drawStr(0, 23, line);

  snprintf(line, sizeof(line), "P:%+5.1f  R:%+5.1f deg", livePitchDeg, liveRollDeg);
  u8g2.drawStr(0, 35, line);

  bool remOnline = gotRemotePkt && ((millis() - lastRemRxMs) < 3500);
  if (remOnline) {
    snprintf(line, sizeof(line), "REM Key:[%c] Shots:%u", rxRemPkt.lastKey, savedShots);
    u8g2.drawStr(0, 48, line);

    if (rxRemPkt.rfidLen > 0) {
      snprintf(line, sizeof(line), "UID:%02X:%02X:%02X:%02X",
               rxRemPkt.rfidUid[0], rxRemPkt.rfidUid[1],
               rxRemPkt.rfidUid[2], rxRemPkt.rfidUid[3]);
    } else {
      snprintf(line, sizeof(line), "RFID: Ready (No Tag)");
    }
    u8g2.drawStr(0, 60, line);
  } else {
    snprintf(line, sizeof(line), "REM: Waiting... Sh:%u", savedShots);
    u8g2.drawStr(0, 48, line);
    u8g2.drawStr(0, 60, "Press D7: Photo+Audio");
  }

  u8g2.sendBuffer();
}

// ── SETUP ─────────────────────────────────────────────────────────────────────
void setup() {
  Serial.begin(115200);
  delay(800);
  Serial.println("\n=== STAGE 1B: XIAO ESP32-S3 SENSE CAMERA BOX DIAGNOSTIC ===");
  Serial.printf("Total PSRAM: %u bytes\n", ESP.getPsramSize());

  pinMode(PIN_BTN, INPUT_PULLUP);

  strip.begin();
  strip.setBrightness(255);  // Per-color brightness controlled via SAFE_LED_BRI
  strip.clear();
  strip.show();

  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  Wire.setClock(400000);  // 400 kHz for MPU6050 + VL53L1X
  scanI2CBus();

  if (oledOk) {
    u8g2.begin();
  }

  if (mpuOk) {
    if (mpu.begin(0x68, &Wire)) {
      mpu.setAccelerometerRange(MPU6050_RANGE_4_G);
      mpu.setGyroRange(MPU6050_RANGE_500_DEG);
      mpu.setFilterBandwidth(MPU6050_BAND_21_HZ);
      // Apply initial orientation based on current gravity vector
      detectAndApplyOrientation();
    } else {
      mpuOk = false;
    }
  }

  if (tofOk) {
    tofSensor.setBus(&Wire);
    tofSensor.setTimeout(200);
    if (tofSensor.init()) {
      tofSensor.setDistanceMode(VL53L1X::Long);
      tofSensor.setMeasurementTimingBudget(50000);  // 50 ms budget
      tofSensor.startContinuous(50);
    } else {
      tofOk = false;
    }
  }

  sdOk  = initMicroSD();
  camOk = initCameraOV5640();
  initDualAudioI2S();
  initEspNow();
  drawCameraHud();
}

// ── LOOP ──────────────────────────────────────────────────────────────────────
void loop() {
  // Reply immediately to Remote packets (accurate RTT measurement + Remote buzzes)
  if (pendingAckReply) {
    pendingAckReply   = false;
    greenFlashUntilMs = millis() + 180;
    playToneHz(1174.6f, 25, 4000);  // Quiet click on speaker
    sendCamPacket(MSG_ACK);
  }

  if (remoteCaptureReq) {
    remoteCaptureReq = false;
    runCaptureAndAudioTest();
  }

  // Local push-button D7 → snapshot + mic/speaker test
  bool reading = digitalRead(PIN_BTN);
  if (reading != lastBtnReading) {
    lastDebounceMs = millis();
  }
  if ((millis() - lastDebounceMs) > 25) {
    if (reading != stableBtnState) {
      stableBtnState = reading;
      if (stableBtnState == LOW) {
        runCaptureAndAudioTest();
      }
    }
  }
  lastBtnReading = reading;

  // 20 Hz sensor + LED update
  static uint32_t lastFastTickMs = 0;
  if (millis() - lastFastTickMs >= 50) {
    lastFastTickMs = millis();
    updateSensorsAndLeds();
  }

  // 10 Hz OLED refresh
  static uint32_t lastOledMs = 0;
  if (millis() - lastOledMs >= 100) {
    lastOledMs = millis();
    drawCameraHud();
  }

  // 1 Hz ESP-NOW heartbeat
  static uint32_t lastHeartbeatMs = 0;
  if (millis() - lastHeartbeatMs >= 1000) {
    lastHeartbeatMs = millis();
    sendCamPacket(MSG_STATE_HEARTBEAT);
  }

  // 2 Hz adaptive OLED orientation check (500 ms interval with hysteresis built in)
  static uint32_t lastOrientMs = 0;
  if (millis() - lastOrientMs >= 500) {
    lastOrientMs = millis();
    detectAndApplyOrientation();
  }
}
