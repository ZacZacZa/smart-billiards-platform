# AI Escape Room — Game Mode Manual

This file is the source of truth. The Google Doc copy is at
https://docs.google.com/document/d/1-QA-xNchwmtadU7l7tUHcoYzuIufeao8hpKXheV_DrI/edit
(after edits, republish with `--update 1-QA-xNchwmtadU7l7tUHcoYzuIufeao8hpKXheV_DrI` and re-run `python3 scripts/apply_manual_branding.py 1-QA-xNchwmtadU7l7tUHcoYzuIufeao8hpKXheV_DrI` — publishing wipes the branding).

The AI Escape Room turns the Smart Billiards hardware into a self-contained escape game: the Remote (ESP32-C6) is the game engine the players hold, and the Camera Box (ESP32-S3) is the "eye" that judges objects, lights up, and talks. Everything runs offline: no internet, no laptop, no external AI service.

| Unit | Role in escape mode |
|---|---|
| Remote (XIAO ESP32-C6) | Game engine: riddles and clues on the OLED, RFID badge scanner with proximity haptics, keypad digicodes, Morse on the side button, setup portal for the Game Master |
| Camera Box (XIAO ESP32-S3) | COMPANION boot mode: enrolls and recognizes objects held in front of the lens, LED ring feedback, spoken lines from SD card audio |

> **New to all of this? Start at section 1 and follow the numbered steps exactly. No programming experience needed: you will install one program, click Upload twice, and do the rest from your phone.**

---

## 1. From zero to your first game (step by step)

Everything in this section happens once. Later games only need section 2 (Game Master setup) and section 3 (play).

### 1.1 What you need on the table

- The **Remote** and the **Camera Box**, soldered and passing the multimeter checks (README sections 2-4)
- A **MicroSD card** (32 GB) for the Camera Box
- Your **computer** (Mac or Windows) with a USB-C data cable (a charge-only cable will not work)
- Your **phone** (anything with a browser)
- A few **RFID badges/cards** (MIFARE Classic or NTAG, the kind used for access cards)
- **2-3 household objects** with distinct colors and shapes, e.g. a red apple, a blue mug, a banana

### 1.2 One-time computer setup (~30 minutes)

1. Download **Arduino IDE 2.x** from [arduino.cc/en/software](https://www.arduino.cc/en/software) and install it like any app.
2. Open it once. On Mac: **Arduino IDE → Settings**. On Windows: **File → Preferences**.
3. Find **Additional boards manager URLs**, paste this line, click OK:
   ```
   https://raw.githubusercontent.com/espressif/arduino-esp32/gh-pages/package_esp32_index.json
   ```
4. Open **Tools → Board → Boards Manager**. Search `esp32`. Install **"esp32 by Espressif Systems"** (version 3.0.4 or newer). It is about 400 MB, this takes a while.
5. Open **Tools → Manage Libraries**. One by one, search each exact name below and click Install on the matching entry:

   | Search for | Install the one by | Used by |
   |---|---|---|
   | U8g2 | olikraus | both units (OLED screens) |
   | Keypad | Mark Stanley, Alexander Brevig | Remote |
   | Adafruit PN532 | Adafruit | Remote (RFID) |
   | ArduinoJson | Benoit Blanchon | Remote (v7.x when asked) |
   | Adafruit MPU6050 | Adafruit | Camera Box |
   | Adafruit Unified Sensor | Adafruit | Camera Box |
   | VL53L1X | Pololu | Camera Box (laser distance) |
   | Adafruit NeoPixel | Adafruit | Camera Box (LED ring) |

6. Format the MicroSD card as **FAT32** (not exFAT):
   - **Mac**: `diskutil list` to find the card (e.g. `/dev/disk4`), then `sudo diskutil eraseDisk FAT32 BILLIARDS MBRFormat /dev/disk4`
   - **Windows**: right-click the card in Explorer → Format → File system **FAT32** → Start
7. Put the card in the Camera Box (gold contacts facing the board).

### 1.3 Flash the Camera Box (~5 minutes)

"Flash" means: copy the program from the computer onto the box.

1. In Arduino IDE, open: `firmware/CameraBox_S3/Stage3_CameraServer/Stage3_CameraServer.ino`
2. Set the board options in the **Tools** menu (this exact list):
   - **Board** → esp32 → **XIAO_ESP32S3**
   - **PSRAM** → **OPI PSRAM**
   - **Flash Size** → **8MB (64Mb)**
   - **USB CDC On Boot** → **Enabled**
3. Plug the Camera Box into the computer with the USB-C cable.
4. **Tools → Port** → select the new port (name contains `usbmodem`).
5. Click the **Upload** button (the → arrow at the top).
6. If it fails with a connection error: hold the tiny **BOOT** button on the box, press and release **RESET**, release BOOT, then click Upload again.
7. **Success looks like:** "Done uploading" at the bottom, the LED ring plays a short animation, and the OLED shows `MODE SELECT` with two lines: BILLIARD and COMPANION.

> If you get red text and a compile error instead: the firmware has not had its first compile pass yet. Copy the full error and bring it to your next Claude Code session; the fix will be small.

### 1.4 Flash the Remote (~5 minutes)

1. Open: `firmware/Remote_C6/Stage4_Escape_Remote/Stage4_Escape_Remote.ino`
2. Tools menu:
   - **Board** → esp32 → **XIAO_ESP32C6**
   - **USB CDC On Boot** → **Enabled**
3. Plug in the Remote, select its port, click **Upload** (same BOOT+RESET trick if it fails).
4. **Success looks like:** a double vibration buzz and the OLED showing `REM ... CAM` or `NOCAM`.

> Write the board settings for each unit on a sticky note. You will switch between them whenever you reflash.

### 1.5 Phone setup (~1 minute)

The phone talks to the hardware over the WiFi hotspot the hardware creates. No app store, no account:

- **Camera Box** (billiards or checking the box): join WiFi `SmartBilliards-CAM`, password `billiards123`, open `http://192.168.4.1`
- **Remote setup portal** (game master work): join WiFi `EscapeRemote-Setup`, password `escape123`, open `http://192.168.4.1`

On iPhone, use the Share button → **Add to Home Screen** for an app-like icon.

> Your phone may complain the WiFi "has no internet" and try to drop it. Tell it to stay connected (on iPhone it usually just works; on Android tap "Keep WiFi connection"). There is no internet on these networks by design.

### 1.6 Your first game (~15 minutes)

The Remote already contains a demo scenario, so this needs no editing, only enrolling:

1. **Power on the Camera Box.** On its OLED menu, tap the side button once so COMPANION is highlighted, then hold it ~1 second to confirm. The OLED says `COMPANION MODE`.
2. **Power on the Remote.** Type `*#99` on its keypad. The OLED says `SETUP` and shows a WiFi name.
3. **On your phone:** join `EscapeRemote-Setup` and open `http://192.168.4.1`. You see the setup portal.
4. **Enroll your objects** (teach the box what to recognize):
   - In "Objects on the Camera Box", type `red_disc` and click **Enroll**.
   - Within 15 seconds, hold your red object 20-40 cm in front of the box's lens (about a forearm's length). The portal confirms with an id and a hue number.
   - Repeat with a blue object named `blue_block`.
5. **Register 3 badges:**
   - Hold badge 1 flat under the Remote's bottom (the RFID reader is inside, centered).
   - In the portal section 1, click **Read last scanned UID** — a code like `AB:12:CD:34` appears.
   - In section 2, name it exactly `Clue_01`, add a fun clue text, pick a color, click **Save badge**.
   - Repeat for `Clue_02` and `Clue_03`. Then hide the three badges around the room.
6. **Restart the Remote:** hold its side button ~3 seconds. It reboots to the normal HUD.
7. **Play:** press `*` then `1`. Work through: a color riddle (show anything red to the box), two object riddles (your enrolled objects), the badge sequence (scan Clue_01, 02, 03 in order), the digicode `4815` then `#`, and Morse SOS on the side button (three short, three long, three short presses).
8. Victory screen, victory buzz, rainbow ring. You escaped.

### 1.7 If something goes wrong

| Symptom | Do this |
|---|---|
| Upload fails / "no port" | USB cable must be a data cable. Try the BOOT+RESET trick (1.3 step 6). Check the board name in Tools is exactly `XIAO_ESP32S3` or `XIAO_ESP32C6`. |
| Red compile error | Copy the whole error text, bring it to your next Claude Code session (first compile pass is still pending; fixes will be small). |
| OLED blank on either unit | I2C solder joint on D4/D5. Reflash the Stage 1A/1B diagnostic sketch (README section 7) to test hardware separately. |
| Portal page will not load | You must be on the `EscapeRemote-Setup` WiFi. Turn mobile data off if the phone keeps switching away. |
| Box never reacts to objects | Distance must be 20-40 cm. Good light helps. On the escape web panel (1.5, Camera Box address) click **Re-capture baseline** after moving the box. |
| "Not that: X" when it should match | Re-enroll the object in the game's actual lighting. If two objects share a color, the box can confuse them: pick more distinct objects. |
| Remote says NOCAM | Box must be on, in COMPANION mode, within a few meters. |
| Forgot the portal WiFi password | `escape123`. Billiards WiFi: `billiards123`. |

---

## 2. Game flow (player view)

1. Power on the Camera Box, pick **COMPANION** on the boot menu (long press).
2. Power on the Remote. Its OLED shows the billiards HUD. Press `*` then `1`.
3. The Remote walks the scenario deck stage by stage:
   - **Camera riddles**: the OLED shows a riddle. Find the object it describes and hold it 20-40 cm in front of the Camera Box lens. The box lights its ring white, spins cyan while thinking, then flashes green (correct) or red (wrong). Wrong but recognized: the Remote says what it saw ("Not that: spoon") and the box speaks "I'm not looking for a spoon, sorry" if the audio clips are on the SD card.
   - **Badge hunts**: scan hidden RFID badges by holding the Remote over them. The vibration motor is your hot/cold meter: slow soft pulses at the edge of the 2-6 cm read range, fast strong pulses when you are right on it. Hold steady about a second to lock the badge in.
   - **Badge sequences**: scan 3 badges in an exact order. Wrong order: trap buzz, sequence resets.
   - **Digicodes**: enter a PIN on the keypad (`#` = submit, `*` = clear).
   - **Morse input**: tap a word on the side button (short press = dot < 300 ms, long = dash, pause = next letter).
   - **Morse output**: the motor buzzes a word at you. Decode it, press the side button to continue.
   - **Safe cracker**: enter combo digits one at a time; a distinct CLICK pulse confirms each right tumbler, a harsh buzz resets you.
   - **Precision hold**: hold the side button for an exact duration with no visible timer.
4. Clear every stage: victory screen, victory buzz, rainbow ring on the box.

Fail a stage twice and its hint appears at the bottom of the OLED. The GM can always bypass a camera riddle with a press of the side button (D1).

## 3. Game Master setup (before the game)

### Enter the setup portal

On the Remote: hold the side button (D1) at power-on, or type `*#99` on the keypad from the billiards HUD. The Remote starts a WiFi hotspot:

- SSID `EscapeRemote-Setup`, password `escape123`
- Open `http://192.168.4.1` on your phone

Everything persists in the Remote's flash (survives power-off).

### Register RFID badges (up to 20)

1. Hide nothing yet. Hold a badge under the Remote (bottom face, the PN532 side).
2. In the portal, section 1: click **Read last scanned UID**. The UID auto-fills.
3. Give it a name (e.g. `Clue_01`), the OLED text players see when they find it, a ring color for the Camera Box, and a role (CLUE / KEYCARD / TRAP / HINT).
4. **Save badge**. Repeat for every badge. Re-registering the same UID overwrites it.

### Enroll objects on the Camera Box

Object recognition is teach-in, exactly like the badges: you show the box each object once before the game, and it recognizes those specific objects later.

1. In the portal, section "Objects on the Camera Box": type a name (short, lowercase, underscores, e.g. `brass_key`; keep it under about 12 chars so OLED lines fit).
2. Click **Enroll**, then hold the object 20-40 cm in front of the lens within 15 seconds.
3. The box captures a signature (color histogram + shape descriptors), stores it on its SD card at `/escape/objects.jsonl`, and answers with the new object id and dominant hue.

Enrollment tips that make judging reliable:

- Enroll **distinct** objects: different colors and different silhouettes. A red mug, a banana and a key ring is a great set; three similar gray remotes is not.
- Enroll **decoys** too. Decoys are what let the box name wrong guesses: if the riddle wants the mug and a player shows the spoon, the box can only say "not looking for a Spoon" if the spoon is enrolled.
- Enroll in the room and lighting the game will happen in. The box diffs against an empty-scene baseline captured at boot (recapture via the web panel or `POST /escape/baseline` if you move things).
- Same color, similar shape = the box may confuse them (color dominates the score). Same shape, different color is safer than the reverse.

### Edit the scenario deck

The portal shows the raw scenario JSON. Edit and **Save to Remote**. Stages run in array order. Types:

```json
{"type": "riddle",         "judge": "color|object", "target": "red_disc",
 "text": "...", "hint": "..."}
{"type": "badge_scan"}                                  // find any unfound registered badge
{"type": "badge_sequence", "badges": ["Clue_01","Clue_02","Clue_03"]}
{"type": "digicode",       "target": "4815"}
{"type": "morse_input",    "target": "SOS"}
{"type": "morse_output",   "target": "HELP"}            // played as haptic Morse
{"type": "safe_cracker",   "combo": ["3","7","1"]}
{"type": "precision_hold", "param": 5000}               // hold ms, ±300 tolerance
```

- `judge: "color"` needs no enrollment: red, orange, yellow, green, blue, purple.
- `judge: "object"` targets must match an enrolled object name exactly.
- Every stage should have `text` (what the OLED shows) and `hint` (after 2 fails).

### Settings and reset

- **Camera Box mode** toggle: off = solo Remote play (camera riddles need a D1 bypass).
- **Reset game progress** clears stage position and found badges.
- Exit the portal: hold D1 ~3 s (the Remote restarts).

## 4. Spoken feedback (optional)

The box speaks by splicing WAV clips from the SD card `/audio/` folder (16 kHz mono 16-bit, same recipe as README §12):

| File | Played when |
|---|---|
| `success.wav` | correct object |
| `not_looking_for.wav` | wrong object, before the name |
| `obj_<name>.wav` | per enrolled object, e.g. `obj_brass_key.wav` |
| `cue_<n>.wav` | badge audio cue (audioCueId in ESP-NOW badge events) |

Missing clips fall back to chimes. Generate them on macOS with built-in tools only (nothing to install) — easiest via the repo script:

```bash
scripts/make_audio.sh                          # base set (success, not_looking_for) → audio_out/
scripts/make_audio.sh obj spoon "spoon"        # one object clip → audio_out/obj_spoon.wav
scripts/make_audio.sh cue 3 "You found clue three"
# then copy the .wav files to the SD card's /audio/ folder
```

By hand, the equivalent commands are:

```bash
say -v Zoe -r 170 "I'm not looking for a" -o nl.aiff && afconvert -f WAVE -d 'LEI16@16000' nl.aiff audio/not_looking_for.wav
say -v Zoe -r 170 "spoon" -o s.aiff && afconvert -f WAVE -d 'LEI16@16000' s.aiff audio/obj_spoon.wav
```

## 5. Dev loop without hardware

```bash
./.venv/bin/python vision/mock_camera_box.py --synthetic   # http://localhost:8080/
```

Open `http://localhost:8080/escape.html`:

- **Plant object** simulates holding something to the lens (color + shape + optional imagenet-stub label).
- **Enroll** stores a signature in `vision/mockdata/escape/objects.jsonl`.
- **Verify** runs the real judging pipeline (baseline diff, blob, hue histogram + Hu moments, nearest match) and speaks the verdict line with your browser's speech synthesis.
- The mock runs the same constants and math as the firmware (`recognize.cpp`), so thresholds tuned here transfer to hardware. Tune them in one place: `ESCAPE` dict in the mock, mirrored defines in `recognize.h`.

Remote logic tests (no Arduino needed):

```bash
cd firmware/Remote_C6/Stage4_Escape_Remote/test
g++ -std=c++17 -I.. host_tests.cpp ../morse.cpp -o host_tests && ./host_tests
```

## 6. Protocol reference (ESP-NOW, channel 1)

`escape_protocol.h` (one copy per sketch, keep in sync). `EscapePacket` is 54 bytes packed; the existing 25-byte `DiagPacket` heartbeat keeps running for link status. Receivers discriminate by length.

| Type | Direction | Payload |
|---|---|---|
| `ESC_BADGE_EVENT` | Remote → Box | uid, ring rgb + useLed, audioCueId |
| `ESC_VERIFY_REQ` | Remote → Box | riddleId, judge (0 color / 1 object / 2 imagenet), target[24], timeoutMs |
| `ESC_VERIFY_RESULT` | Box → Remote | riddleId, status (match/no_match/timeout/busy/error), confidence 0-255, label[24] (identified object even on a miss) |
| `ESC_ENROLL_REQ` | Remote → Box | name[24], timeoutMs |
| `ESC_ENROLL_RESULT` | Box → Remote | object id, dominant hue, blob area, status |
| `ESC_RING_CMD` | Remote → Box | pattern (off/solid/pulse_white/spin_cyan/flash_green/flash_red/rainbow) + rgb |
| `ESC_ACK` | Box → Remote | reserved |

Object signatures never cross ESP-NOW; they live on the box SD. Riddle text never crosses either; it lives in the Remote's scenario deck.

## 7. HTTP API (box, COMPANION mode)

Same semantics as the mock (`vision/mock_camera_box.py` docstring). In BILLIARD boot mode these return 400.

| Endpoint | Method | Body / response |
|---|---|---|
| `/escape/enroll` | POST | `{name, timeout_ms?}` → `{ok, id, name, hue, area}`; waits for ToF 150-450 mm |
| `/escape/objects` | GET | `{objects: [{id, name, hue, area}]}` |
| `/escape/objects/<id>` | DELETE | remove one |
| `/escape/verify` | POST | `{judge, target, timeout_ms?}` → `{status: "pending"}` (409 when busy) |
| `/escape/verify` | GET | `{status, label, confidence, judge, target}` |
| `/escape/ring` | POST | `{pattern, rgb: [r,g,b]}` |
| `/escape/baseline` | POST | re-capture the empty-scene reference |

`/frame` and the MJPEG `/stream` are disabled in COMPANION mode (the judge owns the camera).

## 8. How the judging works

1. **Baseline**: empty scene captured at boot (grayscale 160x120).
2. **Trigger**: VL53L1X reads 150-450 mm (an object held in the 20-40 cm sweet spot).
3. **Capture**: RGB565 QQVGA frame, diffed against the baseline per pixel (> 25 luma delta).
4. **Blob**: largest connected component ≥ 250 px, interior holes filled (moving background objects can punch holes in the diff; the silhouette must not depend on them).
5. **Signature**: 18-bin hue histogram (saturated pixels only) + 7 Hu moments (rotation/scale invariant shape) + aspect + extent.
6. **Score**: `0.6 x color distance + 0.4 x shape distance` against every enrolled object; nearest wins if confidence ≥ 0.62. The verdict is `identified == target`, and the identified name is always returned, which is what powers the named-miss lines.

## 9. File map

| Path | What |
|---|---|
| `firmware/Remote_C6/Stage4_Escape_Remote/` | Remote game engine sketch (modules: game_engine, storage_mgr, rfid_scanner, haptics_core, input_mgr, morse, scan_logic, oled_ui, espnow_link, setup_portal) |
| `firmware/Remote_C6/Stage4_Escape_Remote/data/` | Optional LittleFS image: default scenario.json + badges.json (the Remote has the same deck compiled in, so uploading this is never required) |
| `firmware/Remote_C6/Stage4_Escape_Remote/test/` | host logic tests (90 checks) |
| `firmware/CameraBox_S3/Stage3_CameraServer/escape.cpp` | companion mode: enroll/verify FSM, ESP-NOW, ring, audio |
| `firmware/CameraBox_S3/Stage3_CameraServer/recognize.cpp/.h` | signature extraction + scoring (mirror of the mock) |
| `*/escape_protocol.h` (both sketches) | shared ESP-NOW protocol |
| `vision/mock_camera_box.py` | mock with `/escape/*` + recognition engine |
| `webapp/escape.html` + `escape.js` | dev panel (enroll, plant, verify, ring, events) |
