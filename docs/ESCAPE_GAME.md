# AI Escape Room — Game Mode Manual

This file is the source of truth. The Google Doc copy is at
https://docs.google.com/document/d/1-QA-xNchwmtadU7l7tUHcoYzuIufeao8hpKXheV_DrI/edit
(after edits, republish with `--update 1-QA-xNchwmtadU7l7tUHcoYzuIufeao8hpKXheV_DrI` and re-run `python3 scripts/apply_manual_branding.py 1-QA-xNchwmtadU7l7tUHcoYzuIufeao8hpKXheV_DrI` — publishing wipes the branding).

The AI Escape Room turns the Smart Billiards hardware into a self-contained escape game: the Remote (ESP32-C6) is the game engine the players hold, and the Camera Box (ESP32-S3) is the "eye" that judges objects, lights up, and talks. Everything runs offline: no internet, no laptop, no external AI service.

| Unit | Role in escape mode |
|---|---|
| Remote (XIAO ESP32-C6) | Game engine: riddles and clues on the OLED, RFID badge scanner with proximity haptics, keypad digicodes, Morse on the side button, setup portal for the Game Master |
| Camera Box (XIAO ESP32-S3) | COMPANION boot mode: enrolls and recognizes objects held in front of the lens, LED ring feedback, spoken lines from SD card audio |

Status: firmware written and logic-tested (90 host checks), mock verified end to end. Not yet compile-tested in Arduino IDE, hardware not soldered. The dev loop below works today without any hardware.

---

## 1. Game flow (player view)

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

## 2. Game Master setup (before the game)

### Enter the setup portal

On the Remote: hold the side button (D1) at power-on, or type `*#99` on the keypad from the billiards HUD. The Remote starts a WiFi hotspot:

- SSID `EscapeRemote-Setup`, password `escape123`
- Open `http://192.168.4.1` on your phone

Everything persists in the Remote's LittleFS flash (survives power-off).

### Register RFID badges (up to 20)

1. Hide nothing yet. Hold a badge under the Remote (Face 2, the PN532 side).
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

## 3. Spoken feedback (optional)

The box speaks by splicing WAV clips from the SD card `/audio/` folder (16 kHz mono 16-bit, same recipe as README §12):

| File | Played when |
|---|---|
| `success.wav` | correct object |
| `not_looking_for.wav` | wrong object, before the name |
| `obj_<name>.wav` | per enrolled object, e.g. `obj_brass_key.wav` |
| `cue_<n>.wav` | badge audio cue (audioCueId in ESP-NOW badge events) |

Missing clips fall back to chimes. Generate them on macOS:

```bash
say -v Zoe -r 170 "I'm not looking for a" -o nl.aiff && ffmpeg -i nl.aiff -ar 16000 -ac 1 audio/not_looking_for.wav
say -v Zoe -r 170 "spoon" -o s.aiff && ffmpeg -i s.aiff -ar 16000 -ac 1 audio/obj_spoon.wav
```

## 4. Dev loop without hardware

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

## 5. Protocol reference (ESP-NOW, channel 1)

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

## 6. HTTP API (box, COMPANION mode)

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

## 7. How the judging works

1. **Baseline**: empty scene captured at boot (grayscale 160x120).
2. **Trigger**: VL53L1X reads 150-450 mm (an object held in the 20-40 cm sweet spot).
3. **Capture**: RGB565 QQVGA frame, diffed against the baseline per pixel (> 25 luma delta).
4. **Blob**: largest connected component ≥ 250 px, interior holes filled (moving background objects can punch holes in the diff; the silhouette must not depend on them).
5. **Signature**: 18-bin hue histogram (saturated pixels only) + 7 Hu moments (rotation/scale invariant shape) + aspect + extent.
6. **Score**: `0.6 x color distance + 0.4 x shape distance` against every enrolled object; nearest wins if confidence ≥ 0.62. The verdict is `identified == target`, and the identified name is always returned, which is what powers the named-miss lines.

## 8. File map

| Path | What |
|---|---|
| `firmware/Remote_C6/Stage4_Escape_Remote/` | Remote game engine sketch (modules: game_engine, storage_mgr, rfid_scanner, haptics_core, input_mgr, morse, scan_logic, oled_ui, espnow_link, setup_portal) |
| `firmware/Remote_C6/Stage4_Escape_Remote/data/` | LittleFS image: default scenario.json + badges.json |
| `firmware/Remote_C6/Stage4_Escape_Remote/test/` | host logic tests (90 checks) |
| `firmware/CameraBox_S3/Stage3_CameraServer/escape.cpp` | companion mode: enroll/verify FSM, ESP-NOW, ring, audio |
| `firmware/CameraBox_S3/Stage3_CameraServer/recognize.cpp/.h` | signature extraction + scoring (mirror of the mock) |
| `*/escape_protocol.h` (both sketches) | shared ESP-NOW protocol |
| `vision/mock_camera_box.py` | mock with `/escape/*` + recognition engine |
| `webapp/escape.html` + `escape.js` | dev panel (enroll, plant, verify, ring, events) |

## 9. Flashing notes

- **Remote**: board `XIAO_ESP32C6`, USB CDC On Boot **Enabled**. New library vs earlier stages: **ArduinoJson v7** (Library Manager).
- **Camera Box**: unchanged settings (`XIAO_ESP32S3`, OPI PSRAM, 8 MB flash).
- **Remote LittleFS image**: upload `firmware/Remote_C6/Stage4_Escape_Remote/data/` with the Arduino LittleFS upload plugin. Not strictly required: if `scenario.json` is missing, the Remote runs the compiled-in default deck and the portal saves whatever you edit.
- First Arduino IDE compile pass is still pending for both sketches (same status as the rest of the firmware). Expect minor fixes on first compile; the logic is host-tested.
