# Smart Billiards & Interactive Vision Game Platform

A dual-unit portable system built inside two identical **100 × 68 × 50 mm** ABS enclosures on 40 × 60 mm perfboards. Both units communicate over ESP-NOW (sub-10 ms) and optionally Wi-Fi for cloud/AI features.

| Unit | MCU | Role |
|---|---|---|
| Camera Box | Seeed Studio XIAO ESP32-S3 Sense | 160° camera, IMU, ToF laser, speaker, LED ring, OLED |
| Remote | Seeed Studio XIAO ESP32-C6 | Keypad, NFC/RFID, OLED, haptic motor |

---

## Table of Contents

1. [Project Overview](#1-project-overview)
2. [Hardware Build Guide](#2-hardware-build-guide)
3. [Components & Purchase List](#3-components--purchase-list)
4. [Electrical Audit Notes](#4-electrical-audit-notes)
5. [Power & Current Budget](#5-power--current-budget)
6. [Software Installation — Step by Step](#6-software-installation--step-by-step)
7. [Flashing the Firmware](#7-flashing-the-firmware)
8. [First Boot Verification](#8-first-boot-verification)
9. [Stage 2 — Offline Object Recognition](#9-stage-2--offline-object-recognition)
10. [Stage 3 — Billiards Tracker (Python)](#10-stage-3--billiards-tracker-python)
11. [Game Modes Reference](#11-game-modes-reference)
12. [SD Card Setup](#12-sd-card-setup)
13. [Troubleshooting](#13-troubleshooting)
14. [Credits & Links](#14-credits--links)

---

## 1. Project Overview

### Camera Box (Face layout)
```
Face 1 (front, 100×68):  OV5640 160° camera inside WS2812B LED ring + VL53L1X ToF + mic
Face 2 (rear,  100×68):  Empty — clamp or tripod mounts here
Face 3 (side A, 100×55): 2 W speaker (offset toward active end)
Face 4 (side B, 100×55): ON/OFF switch + push-button + USB-C (offset toward active end)
Face 5 (active end, 68×55): 1.3" SH1106 OLED (auto-rotates with MPU6050 gravity)
Face 6 (clamp end, 68×55): Completely empty — mount arm / clamp here
```

### Remote (Face layout)
```
Face 1 (top, 100×68):    OLED window (top) + 4×3 membrane keypad (below)
Face 2 (bottom, 100×68): PN532 NFC/RFID module (scan badges from underneath)
Face 3 (right, 100×55):  ON/OFF switch + push-button + USB-C + vibration motor (inner wall)
Faces 4, 5, 6:           Empty comfortable grip surfaces
```

---

## 2. Hardware Build Guide

### Assembly Deck (Lego-style, step-by-step)

The full 19-slide assembly deck with cable counts, instruction text, and pin-level diagrams:

- **Google Slides (v5.1, 16:9):** https://docs.google.com/presentation/d/1iN5WvocQ2NHcRsU2QbhhD1iWUonvbamrFG-nSjXtbwI/edit
- **Printable PDF:** https://drive.google.com/file/d/10FlNodUxH1yOj4PKCEQRxTUPORj-JTUI/view
- **Local files:** `diagrams/assembly_deck/v5/`

Each slide shows: YOU NEED (parts + cable count), perfboard layout, pin-to-pin cable routing, INSTRUCTIONS text, and MULTIMETER TEST.

### Interactive wiring diagrams (Lucid)

| Unit | Link |
|---|---|
| Remote v4 (pin-level) | https://lucid.app/lucidchart/cdcda9df-6a4b-4869-930a-1c52d1b41455/edit |
| Camera Box v3 (pin-level) | https://lucid.app/lucidchart/08dcc717-e374-4461-a802-21f218a54951/edit |

### HTML face-layout diagrams

Open in a browser for scaled 2.5 px/mm unfolded nets showing exact component placement:
- `diagrams/camera_box_assembly.html`
- `diagrams/remote_assembly.html`

### Critical pre-assembly checks

1. **Solder BAT+ / BAT- wires to both XIAO underside pads** before inserting boards into sockets (6 cm flexible 26 AWG silicone wire, red/black)
2. **PN532 DIP switches** on the Remote module: SEL0 = ON, SEL1 = OFF (I2C mode)
3. **Camera Box power rail**: MAX98357A amp and WS2812B ring both run from V_BAT_SW (switched LiPo rail), NOT the XIAO 3V3 pin — peak current would brownout the regulator
4. **Speaker BTL**: never connect either speaker lead to GND
5. **MicroSD pins D8/D9/D10** on the S3: leave completely unconnected — Sense board routes these internally
6. **WS2812B DIN**: direct connection from D3, no 330 Ω resistor
7. **Motor (+)**: connect to 3V3 rail — never to BAT+. At 4.2 V fully charged, BAT+ exceeds the 3 V motor rating

### Multimeter pre-power checks (Lexman LX-M-1000)

| Step | Mode | What to check | Expected |
|---|---|---|---|
| 1 | Resistance | V_BAT_SW vs GND | > 10 kΩ (no bridge) |
| 2 | Continuity | ON/OFF switch input vs output | OL off / < 0.5 Ω on |
| 3 | Resistance | Speaker+ to Speaker− | 7–8.5 Ω |
| 4 | Resistance | Either speaker pin to GND | OL (no path to GND) |
| 5 | Continuity | D8, D9, D10 to adjacent pins | OL — no bridges |
| 6 | DC Voltage | V_BAT_SW (switch ON) | 3.65–4.20 V |
| 7 | DC Voltage | 3V3 rail (XIAO inserted, ON) | 3.25–3.35 V |

---

## 3. Components & Purchase List

### Still to buy

| Component | Qty | Purpose |
|---|---|---|
| 100 nF film capacitor | 1 | Remote — across vibration motor terminals (brush-noise EMI suppression) |
| 1N4148 signal diode | 1 | Remote — flyback protection across motor (stripe/cathode to motor+) |
| 100 uF electrolytic, ≥10 V | 1 | Remote — 3V3 rail bulk decoupling (stripe leg to GND) |

### Already owned / in kit

| Component | Qty | Purpose |
|---|---|---|
| 2N2222A NPN transistor | 1 | Remote — motor driver (verify E-B-C pinout before soldering) |
| 1 kΩ resistor | 1 | Remote — 2N2222A base resistor |
| 470 uF / 25 V electrolytic | 1 | Camera Box — V_BAT_SW rail smoothing (stripe leg to GND) |

### What you do NOT need to buy

- **330 Ω on WS2812B DIN**: direct connection per spec — do not add
- **100 kΩ on MAX98357A SD_MODE**: floating SD_MODE is correct (enables L+R/2 sum mode)
- **External I2C pull-up resistors**: MPU6050 breakout has built-in 2.2 kΩ pull-ups (marked 222)
- **Additional 2.2 kΩ resistors**: only needed if I2C fails at 400 kHz (see Section 4)

---

## 4. Electrical Audit Notes

### I2C Pull-up Resistors — Camera Box 400 kHz bus

The three I2C breakout modules (OLED, MPU6050, VL53L1X) carry onboard pull-up resistors. At 400 kHz, the parallel combination of three sets can drop below 1 kΩ, which is too aggressive.

**If initialization fails at 400 kHz** (any sensor shows `N` in the diagnostic HUD):
- Do **not** add external pull-ups in parallel
- Option A: Reduce bus speed with `Wire.setClock(200000)` in Stage 1B firmware
- Option B: Add 2.2 kΩ external pull-ups from D4 → 3V3 and D5 → 3V3, then remove (desolder or cut) the onboard pull-ups from one module

### Vibration Motor Supply Voltage

The coin vibrator is rated 3 V / 80 mA. With a 2N2222A Vce(sat) of approximately 0.4 V, the effective voltage at the motor is approximately 2.9 V from the 3V3 rail — ideal. **Never wire motor+ to BAT+**: at 4.2 V fully charged, that exceeds the 3 V motor rating.

### WS2812B Low-Battery Flicker (intentional)

The WS2812B ring requires VCC ≥ 3.5 V. When the LiPo drops below approximately 20% charge, the LEDs may flicker or display incorrect colours. This is intentional and serves as a visual low-battery warning. No hardware change required.

---

## 5. Power & Current Budget

### Camera Box (XIAO ESP32-S3 Sense)

**Main rail V_BAT_SW = 3.5–4.2 V**

| Consumer | Typical | Peak |
|---|---|---|
| XIAO ESP32-S3 (WiFi active) | 200 mA | 400 mA |
| WS2812B ring (55/255 brightness) | 155 mA | 155 mA |
| MAX98357A (audio playback) | 120 mA | 500 mA |
| **Total** | **475 mA (~4.2 h on 2000 mAh)** | **~1.05 A (within 1C)** |

**3V3 rail consumers**

| Consumer | Current |
|---|---|
| OV5640 camera | 45 mA |
| SH1106 OLED | 25 mA |
| MPU6050 IMU | 4 mA |
| VL53L1X ToF (active) | 40 mA |
| **Total** | **~114 mA (well within XIAO ~700 mA output)** |

### Wireless Remote (XIAO ESP32-C6)

**Main rail BAT+ = 3.5–4.2 V**

| Consumer | Typical |
|---|---|
| XIAO ESP32-C6 (WiFi active) | 160 mA (> 8 h on 1350 mAh at idle) |

**3V3 rail consumers**

| Consumer | Typical | Peak |
|---|---|---|
| SH1106 OLED | 25 mA | 25 mA |
| PN532 NFC (scanning) | 150 mA | 150 mA |
| Coin vibrator motor | 100 mA | 100 mA |
| **Total** | **~276 mA** | **~335 mA (~4 h on 1350 mAh)** |

> All components pass voltage compatibility checks. The only marginal item is the WS2812B at < 20% battery (3.5 V = minimum VCC spec) — acceptable by design (see Section 4).

---

## 6. Software Installation — Step by Step

### Step 1 — Install Arduino IDE

1. Download **Arduino IDE 2.x** from [arduino.cc/en/software](https://www.arduino.cc/en/software)
2. Install it, open it once so it creates its sketchbook directory

### Step 2 — Install the ESP32 Board Package

1. In Arduino IDE: **File → Preferences**
2. In "Additional boards manager URLs" add:
   ```
   https://raw.githubusercontent.com/espressif/arduino-esp32/gh-pages/package_esp32_index.json
   ```
3. Click OK
4. Open **Tools → Board → Boards Manager**
5. Search for `esp32` and install **"esp32 by Espressif Systems"** — version **3.0.4 or newer**
6. Wait for download (it's ~400 MB)

### Step 3 — Install Required Libraries

Go to **Tools → Manage Libraries** and install each of these:

| Library Name | Author | Used by |
|---|---|---|
| U8g2 | olikraus | Both units (SH1106 OLED) |
| Keypad | Mark Stanley, Alexander Brevig | Remote — 4×3 matrix keypad |
| Adafruit PN532 | Adafruit | Remote — NFC/RFID reader |
| Adafruit MPU6050 | Adafruit | Camera Box — 6-axis IMU |
| Adafruit Unified Sensor | Adafruit | Camera Box — dependency |
| VL53L1X | Pololu | Camera Box — laser ToF sensor |
| Adafruit NeoPixel | Adafruit | Camera Box — WS2812B LED ring |
| ArduinoJson | Benoit Blanchon | Remote — Stage 4 escape mode (LittleFS JSON) |

> Search the exact library name shown in the "Library Name" column. Each one is in the Library Manager.

### Step 4 — Set Up Board Configurations

You need **different settings** for each unit:

**Remote (XIAO ESP32-C6):**
1. Plug the Remote into USB-C
2. Tools → Board → esp32 → **XIAO_ESP32C6**
3. Tools → USB CDC On Boot → **Enabled**
4. Leave all other settings at their defaults

**Camera Box (XIAO ESP32-S3 Sense):**
1. Plug the Camera Box into USB-C
2. Tools → Board → esp32 → **XIAO_ESP32S3**
3. Tools → PSRAM → **OPI PSRAM** ← This is mandatory for camera capture
4. Tools → Flash Size → **8MB (64Mb)**
5. Tools → USB CDC On Boot → **Enabled**

> Write these settings on a sticky note — you will need to switch between them each time you flash a different unit.

### Step 5 — Format the MicroSD Card

The Camera Box **requires FAT32** format (not exFAT):

**On macOS:**
```bash
diskutil list                          # find your SD card disk number, e.g. /dev/disk4
sudo diskutil eraseDisk FAT32 BILLIARDS MBRFormat /dev/disk4
```

**On Windows:**
1. Right-click the SD card in Explorer → Format
2. File system: **FAT32** (not exFAT, not NTFS)
3. Allocation unit size: 32768 bytes
4. Click Format

**On Linux:**
```bash
sudo mkfs.vfat -F 32 -n BILLIARDS /dev/sdX1
```

Insert the formatted card into the XIAO S3 Sense MicroSD slot **before powering on**.

### Step 6 — Prepare SD Card Folders (Optional but Recommended)

Create these folders on the SD card before first use:
```
/models/     ← place .tflite model files here (Stage 2)
/audio/      ← place WAV audio response files here (Stage 2)
/shots/      ← camera captures go here automatically
/logs/       ← match JSON logs go here
```

### Step 7 — Install Python (for Stage 3 Billiards Tracker)

1. Download **Python 3.9+** from [python.org](https://www.python.org/downloads/)
2. Install it, checking "Add Python to PATH"
3. Open a Terminal (macOS/Linux) or Command Prompt (Windows) and run:
   ```bash
   pip install opencv-python numpy requests
   ```
4. Verify:
   ```bash
   python -c "import cv2; print('OpenCV', cv2.__version__)"
   ```

---

## 7. Flashing the Firmware

### Flash the Remote first

1. Open `firmware/Remote_C6/Stage1A_Remote_C6_Diag/Stage1A_Remote_C6_Diag.ino` in Arduino IDE
2. Select board **XIAO_ESP32C6** + USB CDC On Boot **Enabled** (see Step 4 above)
3. Select the correct port under Tools → Port (the XIAO C6 appears as a USB serial device)
4. Click **Upload** (Ctrl+U / Cmd+U)
5. If upload fails: hold the **BOOT button** on the XIAO C6, press **RESET**, release BOOT, then retry Upload

### Flash the Camera Box

1. Open `firmware/CameraBox_S3/Stage1B_Camera_S3_Diag/Stage1B_Camera_S3_Diag.ino`
2. Select board **XIAO_ESP32S3** + PSRAM **OPI PSRAM** + Flash Size **8MB** (see Step 4 above)
3. Select the Camera Box port
4. Click **Upload**
5. If upload fails: same BOOT+RESET trick as above

### How to open Serial Monitor

After flashing, go to **Tools → Serial Monitor**, set baud rate to **115200**. You should see diagnostic output within 1 second of powering on.

---

## 8. First Boot Verification

Power on both units (switch ON). Expected behavior:

**Remote:**
- Double haptic buzz on boot (confirms 2N2222A + motor)
- OLED shows: `REM 00:00 | NO CAM` (top bar)
- Once Camera Box is also on: switches to `CAM OK` and shows live ToF + tilt data

**Camera Box:**
- 12-LED rainbow animation on boot
- Two-tone chime from speaker (confirms MAX98357A + audio wiring)
- OLED shows: `CAM:Y SD:Y IMU:Y ToF:Y` (all four should be Y)
- Press D7 button: LED ring goes white → captures JPEG → LED goes red (recording 2 s audio) → LED goes blue (playing back your voice)

**ESP-NOW link:**
- Remote OLED top bar switches from `NO CAM` to `CAM OK`
- Press D1 button on Remote: Camera Box captures a photo and plays it back through speaker; Remote buzzes once to confirm ACK received

If any flag shows `N`:

| Flag N | Likely cause |
|---|---|
| CAM:N | OV5640 ribbon not fully latched — open and re-seat the flex cable |
| SD:N | MicroSD not inserted, or not formatted as FAT32 |
| IMU:N | MPU6050 not on I2C bus — check 3V3 and SDA/SCL continuity |
| ToF:N | VL53L1X optical cover still on — peel it off |

---

## 9. Stage 2 — Offline Object Recognition

Stage 2 adds CNN-based recognition. The box works **entirely offline** — no internet needed after setup.

### How to trigger

Press the **D7 button** on the Camera Box (or D1 on the Remote). The LED ring:
1. Pulses white — illuminating the target
2. Spins cyan — processing
3. Flashes the detected color — feedback

The OLED shows the color name, confidence %, and CNN classifier result.

### Three recognition tiers

**Tier 1 — Color + shape (always active, no setup needed):**
Works immediately. HSV histogram detects ball colors (yellow/blue/red/purple/orange/green/maroon/black/white). No model file required.

**Tier 2 — TFLite general classifier (needs model file + library):**

1. Install the library: Library Manager → search `Arduino_TensorFlowLite` → Install
2. Download the MobileNetV1 INT8 model:
   - Visit [www.tensorflow.org/lite/models/image_classification](https://www.tensorflow.org/lite/models/image_classification)
   - Download `mobilenet_v1_1.0_224_quant.tflite` (4.3 MB)
   - Or download the smaller `mobilenet_v1_0.25_224_quant.tflite` (0.5 MB, less accurate)
3. Copy the `.tflite` file to your SD card as `/models/mobilenet_v1_int8.tflite`
4. In `Stage2_OfflineML.ino`, set `#define TFLITE_ENABLED 1`
5. Reflash

**Tier 3 — Custom Edge Impulse model (best accuracy for billiards):**

1. Create a free account at [edgeimpulse.com](https://edgeimpulse.com)
2. Create a new project → "Image classification"
3. Collect training data:
   - Use the Camera Box itself: press D7 to capture JPEGs to `/shots/` on SD
   - Transfer to your computer and upload to Edge Impulse
   - Aim for 50–100 photos per class (ball 1, ball 2, … ball 15, cue ball, no ball)
4. In Edge Impulse: Create Impulse → Image 96×96 → Transfer learning (MobileNetV2)
5. Train (takes ~10 minutes on their free cloud)
6. Deployment → Arduino library → Download ZIP
7. In Arduino IDE: Sketch → Include Library → Add .ZIP Library → select the downloaded ZIP
8. In `Stage2_OfflineML.ino`:
   - Replace the placeholder `#include` with the actual header name from the ZIP
   - Set `#define EDGE_IMPULSE_ENABLED 1`
9. Reflash

### Audio feedback

Place WAV files at `/audio/<color_name>.wav` on the SD card for spoken responses.
Example filenames: `yellow.wav`, `red.wav`, `black_8-ball.wav`, `white_cue_ball.wav`

Generate them with macOS Text-to-Speech (built-in tools only, nothing to install):
```bash
say -v Zoe "Yellow ball detected" -o yellow.aiff
afconvert -f WAVE -d 'LEI16@16000' yellow.aiff yellow.wav
```
Or use the generator script: `scripts/make_audio.sh` (base set) and `scripts/make_audio.sh obj yellow "yellow ball"` (one file).

---

## 10. Stage 3 — Camera Box Server + Web App

Stage 3 is live: `firmware/CameraBox_S3/Stage3_CameraServer/` turns the Camera Box into an autonomous state recorder (ToF obstruction + IMU mount check + frame-diff settling → UXGA captures on SD), serving a companion **web app** at `http://192.168.4.1` (join the `SmartBilliards-CAM` WiFi). The app covers Live view, shot-by-shot History, Place mode (ghost overlay + lock-in chime), score/timer, and settings.

At power-on the box shows a **boot mode menu** on the OLED (side button: short press = switch BILLIARD / COMPANION / AI BOX, long press = validate; hold 3 s later = back to the menu). COMPANION runs the Escape Game perception box (`escape.cpp`), AI BOX the offline object recognizer (`ai_recognition.cpp`).

- **Full software manual:** `docs/SOFTWARE_MANUAL.md` (setup, usage, API, tuning) — also as [Google Doc](https://docs.google.com/document/d/1CATPZGwWKJxvgePnAOJxuKHfMQeqAvYc3taxKXd_ynU/edit)
- **Web app source:** `webapp/` — also deployed in demo mode at **[zacozaco.neocities.org/billiards/](https://zacozaco.neocities.org/billiards/)** (rebuild with `deploy/build_site.py`, upload with `NEOCITIES_API_KEY=... python3 deploy/neocities_upload.py billiards`)
- **Mock box for development:** `./.venv/bin/python vision/mock_camera_box.py --synthetic` → `http://localhost:8080/`

The older Python laptop tracker below still works against the same HTTP API.

### Quick start (legacy Python tracker)

```bash
cd vision/
python billiards_tracker.py --ip 192.168.4.1
```

With Stage 3 firmware the box is at `192.168.4.1` on its own `SmartBilliards-CAM` network. The tracker uses the same `/frame`-style API (mapped onto `/state/latest`, `/telemetry`, `/command`).

**Demo mode (no hardware needed):**
```bash
python billiards_tracker.py --demo
```
Uses your laptop webcam. Place any colorful balls in front of it.

### Keyboard controls in the tracker window

| Key | Action |
|---|---|
| Q | Quit |
| C | Recalibrate table (click 4 corner pockets) |
| V | Toggle VAR / repositioning mode |
| S | Save current ball positions as keyframe |
| Space | Force shot detection |

### VAR / ball repositioning

1. Press S to save ball positions before a shot
2. After a foul or if players want to replay, press V to enter VAR mode
3. The Camera Box LED ring shows a compass arrow pointing toward each ball's saved position
4. LEDs change Red → Amber → Green as each ball approaches its target (±5 mm precision)
5. The Remote haptic motor pulses once when each ball locks in

---

## 11. Game Modes Reference

All modes are available via the 4×3 keypad on the Remote or by tapping RFID badges.

| Mode | Activate | Description |
|---|---|---|
| Smart Billiards | Power on (default) | Full tracking, scoring, VAR, shot clock |
| AI Escape Room | Press `*` then `1` | Riddles, RFID badge hunts, digicodes, Morse, safe-cracker. Camera Box (COMPANION boot mode) recognizes objects you hold up, fully offline — **full manual: [`docs/ESCAPE_GAME.md`](docs/ESCAPE_GAME.md)** (also as [Google Doc](https://docs.google.com/document/d/1-QA-xNchwmtadU7l7tUHcoYzuIufeao8hpKXheV_DrI/edit)) |
| Red Light Green Light | Press `*` then `2` | Motion detection game using 160° camera + ToF + IMU |
| Haptic Safe-Cracker | Press `*` then `3` | Co-op puzzle: tilt box + feel Morse on Remote haptic |
| Laser Radar | Press `*` then `4` | VL53L1X modulates Remote haptic 1–15 Hz by distance |
| Shot Clock Only | Press `*` then `5` | 12-LED countdown ring + voice referee |
| Simon Reflex Duel | Press `*` then `6` | 12 LEDs map to 12 keys — reaction time game |

### Keypad commands in Smart Billiards mode

| Key | Action |
|---|---|
| 1–9 | Manual score override for Player 1 / Player 2 |
| `*` + digit | Mode select (see table above) |
| `#` | Confirm foul / switch active player |
| `0` | Reset shot clock |

### RFID player profiles

Tap an NFC card or badge under the Remote (Face 2). The PN532 reads the UID and loads the matching player profile from SD (`/logs/profiles.json`). Both OLEDs update with the player name, win count, and preferred game mode.

---

## 12. SD Card Setup

The 32 GB MicroSD card must be formatted **FAT32** (see Step 5 above).

### Folder structure

```
/ (root)
├── models/
│   ├── mobilenet_v1_int8.tflite      ← Tier 2 general classifier
│   ├── billiards_ei.tflite           ← Tier 3 Edge Impulse billiards model
│   └── digits_int8.tflite            ← Digit recognizer for ball numbers
├── audio/
│   ├── yellow.wav
│   ├── blue.wav
│   ├── red.wav
│   ├── black_8-ball.wav
│   ├── white_cue_ball.wav
│   ├── locked_in.wav                 ← VAR ball positioned correctly
│   └── ...
├── shots/
│   ├── shot_001.jpg                  ← Auto-saved by D7 press
│   └── ...
└── logs/
    ├── profiles.json                 ← Player RFID profiles
    └── match_YYYY-MM-DD.json         ← Match logs
```

### Generating audio files

**macOS (built-in TTS, nothing to install):**
```bash
say -v Zoe -r 170 "Yellow ball detected" -o yellow.aiff && afconvert -f WAVE -d 'LEI16@16000' yellow.aiff audio/yellow.wav
say -v Zoe -r 170 "Locked in" -o locked.aiff && afconvert -f WAVE -d 'LEI16@16000' locked.aiff audio/locked_in.wav
```

**Free online TTS:**
- [elevenlabs.io](https://elevenlabs.io) (free tier, high quality)
- [ttsmp3.com](https://ttsmp3.com) (simple, no signup)

After generating, convert to 16 kHz mono WAV and place in `/audio/`.

---

## 13. Troubleshooting

### Remote

| Symptom | Likely cause | Fix |
|---|---|---|
| OLED blank | OLED not detected (I2C) | Check 3V3 rail, resolder SDA/SCL to D4/D5 |
| OLED shows garbled text | Using wrong driver | Must use U8g2 SH1106 constructor, NOT SSD1306 |
| PN532 not found (0x24) | DIP switches wrong | Set SEL0=ON, SEL1=OFF on PN532 PCB |
| Haptic motor silent | 2N2222A circuit | Check 1 kΩ resistor and transistor orientation (flat face of TO-92 facing you) |
| Keypad unresponsive | Ribbon connector | Re-seat Dupont ribbon in 1×7 header; check row/col order (R1=D2, R2=D3, R3=D6, R4=D7) |

### Camera Box

| Symptom | Likely cause | Fix |
|---|---|---|
| CAM:N | OV5640 ribbon not latched | Open latch gently, fully seat ~21 mm ribbon, re-lock |
| SD:N | Not FAT32 or not inserted | Reformat as FAT32; insert with gold fingers inward |
| Speaker silent | BTL / MAX98357A | Check VIN on MAX98357A is on V_BAT_SW not 3V3; never ground speaker leads |
| Speaker buzzes loudly | Gain too high | Add 100 kΩ resistor from GAIN pin to GND (sets 3 dB instead of default 9 dB) |
| IMU:N (MPU6050) | I2C address conflict or no power | Measure 3V3 on MPU6050 VCC; check AD0 pin is floating or at GND (not 3V3) |
| ToF:N (VL53L1X) | Optical window cover | Peel off the transparent protective film |
| PSRAM = 0 bytes | PSRAM not enabled | Arduino IDE → Tools → PSRAM → OPI PSRAM |

### ESP-NOW link

| Symptom | Fix |
|---|---|
| Remote shows "NO CAM" | Ensure both units on same Wi-Fi channel (channel 1 hardcoded in both sketches) |
| RTT > 50 ms | Metal enclosure may be attenuating signal — open the lid during testing |
| "ESP-NOW init failed" | Reset both units; check Wi-Fi is in STA mode and not already connected to a router |

### Python Tracker

| Symptom | Fix |
|---|---|
| `ImportError: cv2` | Run `pip install opencv-python` |
| Connection refused | Check Camera Box IP, ensure Stage 3 firmware is flashed and Camera Box is on same network |
| Balls not detected | Try `--calibrate` flag; adjust `MIN_BALL_RADIUS_PX` in the script for your mounting height |

---

## 14. Credits & Links

### Master V2 Specification Document (full hardware, firmware & AI spec)
[Smart Billiards V2 Google Doc](https://docs.google.com/document/d/1Fn7xkwL-mkdPCTcZpNc21cy3QYZQW9iTvatlQCtvz3M/edit)
Includes: component specs, wiring tables, Stage 1A/1B firmware source, complete assembly steps (sections 1–14), electrical audit notes, and power budget.

### Assembly Deck (Lego-style step-by-step)
- [Google Slides v5.1](https://docs.google.com/presentation/d/1iN5WvocQ2NHcRsU2QbhhD1iWUonvbamrFG-nSjXtbwI/edit) — 19 slides, 16 steps, all cables shown, pin labels inside components
- [Printable PDF](https://drive.google.com/file/d/10FlNodUxH1yOj4PKCEQRxTUPORj-JTUI/view)

### Wiring diagrams (Lucid, interactive)
- [Remote v4](https://lucid.app/lucidchart/cdcda9df-6a4b-4869-930a-1c52d1b41455/edit)
- [Camera Box v3](https://lucid.app/lucidchart/08dcc717-e374-4461-a802-21f218a54951/edit)

### Official hardware documentation
- [XIAO ESP32-C6 Getting Started](https://wiki.seeedstudio.com/xiao_esp32c6_getting_started/)
- [XIAO ESP32-S3 Sense Getting Started](https://wiki.seeedstudio.com/xiao_esp32s3_getting_started/)
- [XIAO ESP32-S3 Sense Camera Usage](https://wiki.seeedstudio.com/xiao_esp32s3_camera_usage/)
- [XIAO ESP32-S3 Sense MicroSD](https://wiki.seeedstudio.com/xiao_esp32s3_sense_filesystem/)
- [XIAO ESP32-S3 Sense PDM Microphone](https://wiki.seeedstudio.com/xiao_esp32s3_sense_mic/)
- [ESP-NOW Arduino-ESP32](https://docs.espressif.com/projects/arduino-esp32/en/latest/api/espnow.html)

### Display & sensors
- [U8g2 (SH1106 OLED driver)](https://github.com/olikraus/u8g2)
- [Adafruit MPU6050](https://learn.adafruit.com/mpu6050-6-dof-accelerometer-and-gyro)
- [VL53L1X (Pololu)](https://github.com/pololu/vl53l1x-arduino)
- [Adafruit PN532 NFC](https://learn.adafruit.com/adafruit-pn532-rfid-nfc)
- [MAX98357A I2S Amp](https://cdn-learn.adafruit.com/downloads/pdf/adafruit-max98357-i2s-class-d-mono-amp.pdf)

### ML / offline recognition
- [ESP-DL (Espressif native ML)](https://github.com/espressif/esp-dl)
- [TensorFlow Lite for Microcontrollers](https://www.tensorflow.org/lite/microcontrollers)
- [Edge Impulse (free custom model training)](https://edgeimpulse.com)
- [Teachable Machine (Google)](https://teachablemachine.withgoogle.com)

---

> Built with Claude Code. Hardware by Zac Renault. MIT License.
