# Smart Billiards — Software Manual

Companion software for the Camera Box (XIAO ESP32-S3 Sense): autonomous table-state capture firmware + web app. Hardware build instructions live in the main README; this manual covers everything software.

## 1. What the software does

- The **Camera Box** hosts its own WiFi network (`SmartBilliards-CAM`) and watches the table by itself: laser ToF detects a body over the felt, the IMU verifies the box is mounted flat at the right height, and frame differencing detects when all balls have stopped. When the table is clear and still during a game, it saves a full-resolution photo to the SD card, chimes, and flashes green.
- The **web app** (phone browser) is the companion: live view, shot-by-shot history, Place mode (ghost overlay to rebuild a saved layout), score/timer control, and settings.
- The **OLED** on the box always shows match timer, score, battery %, and status. The **speaker** chimes on captures and Place lock-in.

## 2. One-time setup

### 2.1 Flash the Camera Box firmware

1. Install Arduino IDE 2.x and the esp32 board package (v3.0.4+), plus libraries: `U8g2`, `Adafruit MPU6050`, `Adafruit Unified Sensor`, `VL53L1X` (Pololu), `Adafruit NeoPixel`. (Same list as README section 6.)
2. Open `firmware/CameraBox_S3/Stage3_CameraServer/Stage3_CameraServer.ino`.
3. Board settings: `XIAO_ESP32S3`, PSRAM `OPI PSRAM`, Flash `8MB`, USB CDC On Boot `Enabled`.
4. Upload. First compile takes a few minutes.

### 2.2 Prepare the SD card (FAT32)

Build the app bundle and copy it onto the card:

```bash
python deploy/build_site.py
# then copy the CONTENTS of www_sd/ into the SD card's /www folder
```

Final card layout:

```
/www/         index.html, app.js, api.js, style.css, icons, manifest
/shots/       (created automatically — captured states)
/logs/        (created automatically — game logs)
/models/  /audio/   (Stage 2 features, optional)
```

### 2.3 (Optional) Host the app on Neocities

Upload the contents of `site/` at neocities.org/dashboard (same flow as Dungeon Darts). The hosted copy runs in **demo mode** (bundled sample table images) so anyone can browse the UI without hardware. Real play always uses the copy served by the box itself (see 3.1).

## 3. Daily use

### 3.0 Boot menu (pick a mode)

At power-on the box shows a mode menu on the OLED before anything else starts:

| Mode | What it is |
|------|------------|
| **1 BILLIARD** | The pool-table recorder: WiFi AP + web app + auto-capture (everything in this manual) |
| **2 COMPANION** | The Escape Game perception box: enrolls and recognizes objects held in front of the lens, drives the LED ring and spoken feedback for the escape game, and serves the `/escape/*` endpoints below. Full guide: `docs/ESCAPE_GAME.md` |

Use the **side button** (D7):

- **Short press** (tap): switch between the two modes. The LED ring previews the highlighted mode (green = billiard, blue = companion), so the menu works even with no OLED attached.
- **Long press** (hold ~1 s): validate the highlighted mode (confirmation chime + green flash), then the box boots into it.

To get back to the menu later: **hold the side button ~3 s** at any time in billiards mode and the box reboots into the menu. In companion mode, a long press does the same.

### 3.1 Connect and start a game

1. Clamp the Camera Box above the table, camera pointing straight down, and power it on. Pick **BILLIARD** on the boot menu (long press), then the OLED shows the WiFi name.
2. On your phone: join WiFi `SmartBilliards-CAM` (password `billiards123`).
3. Open `http://192.168.4.1` in Safari. (Add to Home Screen for full-screen app feel.)
4. **First time on a new table: run table calibration** (Settings → Start calibration, see 3.2). Once done it persists on the SD card and reloads at every boot.
5. Game tab → **Start game**. The OLED shows the timer and score, and auto-capture begins.
6. Play. Every time the balls settle with nobody over the table, the box saves the layout (chime + green flash + state counter on OLED).
7. **End game** when done. Captured states stay in History.

### 3.2 Table calibration (per-table setup)

Every table is different: cloth color, mount height (ball size in pixels), lighting. Settings → **Start calibration** runs a 3-step wizard:

1. **Empty table**: remove all balls, tap Measure. The box checks the mount (tilt < 10°, distance 300–2500 mm), learns the laser distance, captures an empty-table baseline, and samples the cloth color.
2. **Measure a ball**: place exactly ONE ball at the table center, step back, tap Measure. The box diffs the live frame against the baseline to find the ball, measures its size in pixels and samples its color. Repeat with different balls (2–4 samples is plenty).
3. **Finish**: the box derives the motion threshold from the measured ball size, **locks camera exposure and white balance** (so hands entering the frame no longer cause brightness drift = false motion detections), and saves everything to `/config/calib.json` on the SD card.

Re-run calibration after moving the box to a different table or changing its height. Run **self-test** (same screen) any time to verify every subsystem Stage 3 depends on: both camera modes, SD read/write, ToF, IMU, OLED, amp, PSRAM.

### 3.3 Mount warnings

If the box is tilted more than ~10° or the laser distance is outside 300–2500 mm, the LED ring pulses red, the OLED shows `CHECK MOUNT!`, the app shows a red banner, and captures pause. Re-clamp, then tap **Recalibrate** (banner or Settings).

### 3.4 Place mode (rebuild a layout)

1. History → open a game → open a state → **Place this layout**.
2. The live view appears with the saved photo as a semi-transparent ghost (opacity slider).
3. Move the balls to match. The box continuously compares the live view with the target; when the layout matches it plays a lock-in chime, turns the ring green, and the OLED shows `PLACE LOCKED!`.

### 3.5 The Remote (Stage 1 firmware)

The Stage 1A Remote links over ESP-NOW: its keypresses reach the app (Settings → events), and the box heartbeat carries the state count. A dedicated Stage 3 Remote sketch (score buttons, OLED scoreboard) is planned future work.

## 4. HTTP API reference

Served by the box on port 80 (MJPEG stream on port 81). The mock server (`vision/mock_camera_box.py`) implements the identical API for development.

| Endpoint | Method | Description |
|---|---|---|
| `/` , `/app.js`, … | GET | Static web app from SD `/www` |
| `/shots/<game>/<file>` | GET | Captured JPEG |
| `/stream` (port 81) | GET | MJPEG multipart stream (VGA ~10 fps) |
| `/telemetry` | GET | Active mode (`billiards`/`companion`), FSM state, mount/ToF/IMU, battery, score, place status |
| `/state/latest` | GET | Latest settled-state JPEG |
| `/history` | GET | Games list |
| `/history?game=<id>` | GET | States of one game |
| `/events` | GET | Drain pending events (remote keys, place locks, captures) |
| `/game/start` , `/game/end` | POST | Game lifecycle |
| `/command` | POST | `{score:{p1,p2}}` or `{chime:true}` |
| `/settings` | POST | `{tof_margin_mm, motion_thresh, settle_frames}` |
| `/place/target` | POST | `{state: "/shots/<game>/state_XXXX.jpg"}` |
| `/place/clear` | POST | Leave Place mode |
| `/mount/recalibrate` | POST | Re-learn table distance (table must be clear) |
| `/calibrate/start` | POST | Calibration step 1: mount check + baseline + cloth sample (empty table) |
| `/calibrate/ball` | POST | Calibration step 2: measure one centered ball (repeatable) |
| `/calibrate/finish` | POST | Calibration step 3: derive thresholds, lock exposure, save `/config/calib.json` |
| `/selftest` | GET | Stage 3 readiness check per subsystem |
| `/frame` | GET | Single VGA JPEG (legacy Python tracker endpoint) |
| `/escape/enroll` | POST | COMPANION only: `{name, timeout_ms?}` → enroll the held object, returns `{id, name, hue, area}` |
| `/escape/objects` | GET | COMPANION only: enrolled object list |
| `/escape/objects/<id>` | DELETE | COMPANION only: remove one object |
| `/escape/verify` | POST/GET | COMPANION only: `{judge, target, timeout_ms?}` arms judging; GET polls `{status, label, confidence}` |
| `/escape/ring` | POST | COMPANION only: `{pattern, rgb}` LED ring override |
| `/escape/baseline` | POST | COMPANION only: re-capture the empty-scene recognition baseline |

In COMPANION mode `/frame` and `/stream` are disabled (the escape judge owns the camera), and `/telemetry` gains an `escape` block (verify status, ring, object list).

## 5. Development without hardware

```bash
# mock box (synthetic pool table, or your webcam without --synthetic)
./.venv/bin/python vision/mock_camera_box.py --synthetic
# web app + API at http://localhost:8080/
```

The mock simulates the whole loop: ball motion, obstruction (a fake "hand" appears every ~25 s), settling, captures to `vision/mockdata/`, Place lock-in, scoring. Use it for any web app change.

Regenerate the Neocities demo assets with `webapp/demo/generate_demo.py`.

## 6. Tuning guide

| Symptom | Fix |
|---|---|
| Captures fire while balls still rolling | Settings → raise **Motion threshold** (default 60 changed px) or **Settle frames** (default 10 = 2 s) |
| Never captures (stuck on MOVING) | Lower Motion threshold; check for flickering light in the room |
| OBSTRUCTED when nobody is over the table | ToF margin too large (default 150 mm) or table distance learned wrong → Recalibrate with a clear table |
| Never detects a person over the table | Raise **ToF obstruction margin** |
| Place mode won't lock | Ensure the camera hasn't moved since the state was captured; raise `placeThresh` in `shared.h` (default 13/255 mean diff) |
| Red mount warning after moving the box | Recalibrate (Settings) |

## 7. Battery telemetry note

All S3 GPIOs are allocated, so battery % is a runtime estimate (100% → 5% over ~9.5 h uptime), flagged `"est": true` in telemetry. For accurate readings, add a MAX17048 fuel gauge (I2C 0x36) to the D4/D5 bus — supported by the wiring, just needs a code hook.

## 8. Maintaining this manual

This file is the source of truth. The Google Doc copy is at
https://docs.google.com/document/d/1CATPZGwWKJxvgePnAOJxuKHfMQeqAvYc3taxKXd_ynU/edit

After editing, republish and re-apply the branding (publish wipes styling):

```bash
python3 ~/.claude/skills/publish-to-drive/publish_to_drive.py publish docs/SOFTWARE_MANUAL.md \
  --update 1CATPZGwWKJxvgePnAOJxuKHfMQeqAvYc3taxKXd_ynU
python3 scripts/apply_manual_branding.py
```

## 9. Roadmap (next sessions)

- **Escape Game / Companion mode** (landed, pending first compile + hardware): COMPANION boot mode runs the full escape box firmware (`escape.cpp` + `recognize.cpp`): object enrollment, camera judging, LED ring and spoken feedback, `/escape/*` endpoints, ESP-NOW `escape_protocol.h` link to the Stage 4 Remote sketch. Guide: `docs/ESCAPE_GAME.md`. Remaining: Arduino IDE compile pass, on-hardware tuning of the recognition thresholds (validated in the mock), spoken-line WAV set.
- **AI Object Recognition Box**: VLM HTTPS POST of a captured frame, spoken answer via the speaker.
- **Real ball tracking**: per-ball positions, pocket detection, 4-corner homography warp (math already prototyped in `vision/billiards_tracker.py`).
- **Stage 3 Remote sketch**: score buttons and scoreboard on the Remote OLED.
