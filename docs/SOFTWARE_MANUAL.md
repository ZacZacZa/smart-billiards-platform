# Smart Billiards — Software Manual

Companion software for the Camera Box (XIAO ESP32-S3 Sense): autonomous table-state capture firmware + web app. Hardware build instructions live in the main README; this manual covers everything software.

## 1. What the software does

- The **Camera Box** hosts its own WiFi network (`SmartBilliards-CAM`) and watches the table by itself: laser ToF detects a body over the felt, the IMU verifies the box is mounted flat at the right height, and frame differencing detects when all balls have stopped. When the table is clear and still during a game, it saves a full-resolution photo to the SD card, chimes, and flashes green.
- The **web app** (phone browser) is the companion: live view, shot-by-shot history, Place mode (ghost overlay to rebuild a saved layout), score/timer control, and settings.
- The **OLED** on the box always shows match timer, score, battery %, and status. The **speaker** chimes on captures and Place lock-in.

## 2. One-time setup (complete beginner walkthrough)

Everything below is installed **on your Mac only**. The phone needs **nothing installed** — the app is a web page the box serves itself. Budget about 45 minutes the first time; after that, re-flashing takes 2 minutes.

> All steps use the repository folder `smart-billiards` you already have on the Mac (the same one as this manual). If you ever need it fresh: clone `ZacZacZa/smart-billiards-platform` from GitHub.

### 2.1 Install Arduino IDE (the tool that puts software on the box)

1. Go to **arduino.cc/en/software** and download **Arduino IDE 2.x** for macOS.
2. Open the downloaded file and drag **Arduino IDE** into **Applications**.
3. Launch it from Applications. First launch takes ~30 s. If macOS asks "are you sure", choose **Open** (normal for apps downloaded from the web).

### 2.2 Add ESP32 board support (one-time, ~5 min)

The IDE doesn't know the XIAO board by default. Give it the ESP32 add-on:

1. In the menu bar: **Arduino IDE → Settings…** (older versions: **File → Preferences**).
2. Find the box **"Additional boards manager URLs"** and paste this exact line:
   `https://raw.githubusercontent.com/espressif/arduino-esp32/gh-pages/package_esp32_index.json`
3. Click **OK**.
4. Click the **board-shaped icon** on the left toolbar (Boards Manager). In the search field type `esp32`.
5. Click **INSTALL** on **"esp32 by Espressif Systems"**. This takes several minutes and downloads a lot — let it finish (progress bar bottom-right).

### 2.3 Install the 4 libraries (~5 min)

1. Click the **books icon** on the left toolbar (Library Manager). You will search-and-install 4 things, one at a time.
2. For each row in this table: type the name in the search field, click **INSTALL** on the matching row, and **if a popup asks about missing dependencies, click "INSTALL ALL"**:

| Search for | Install the one by | Popup about dependencies? |
|---|---|---|
| `U8g2` | oliver | no |
| `Adafruit MPU6050` | Adafruit | yes → Install All |
| `Adafruit NeoPixel` | Adafruit | maybe → Install All |
| `VL53L1X` | Pololu | no |

### 2.4 Open the box software and pick the right board (~2 min)

1. In Arduino IDE: **File → Open…** and navigate to the repo on your Mac:
   `smart-billiards/firmware/CameraBox_S3/Stage3_CameraServer/Stage3_CameraServer.ino` → **Open**.
   The other files (mode_menu, camera_fsm, escape, …) load automatically as tabs. Don't touch them.
2. In the **Tools** menu, set these four things exactly (each opens a submenu):
   - **Board: "XIAO_ESP32S3"** (Tools → Board → esp32 → XIAO_ESP32S3)
   - **PSRAM: "OPI PSRAM"**
   - **Flash Size: "8MB"**
   - **USB CDC On Boot: "Enabled"**

### 2.5 Plug in the box and upload (~5 min)

> Works on the bare XIAO board too (nothing soldered yet): you just won't see the OLED screen or hear sounds — see the Serial Monitor note below.

1. Connect the Camera Box to the Mac with a **USB-C data cable**. Many cheap USB-C cables are charge-only and will not work; if nothing happens in step 2, swap cables first.
2. **Tools → Port** → select the port that just appeared (its name contains `XIAO` or `USB`).
3. If **no port appears at all**: press the tiny **RESET** button on the XIAO **twice, quickly** (this enters bootloader mode), then check **Tools → Port** again.
4. Click the **→ (Upload)** arrow button. The first compile takes several minutes — this is normal, later uploads are fast.
5. Done = the message **"Done uploading"** at the bottom. The box restarts itself and shows the **MODE SELECT** menu (on the OLED, once soldered).

**See what the box is saying (very useful):** click the **magnifying-glass icon** (top right) to open the Serial Monitor, and set the dropdown (bottom right) to **115200 baud**. You'll see the boot log, the menu state, and any errors in plain text. On a bare board this is your only feedback.

### 2.6 Prepare the SD card (the phone app lives on the card) (~10 min)

1. Take the **32 GB FAT32 MicroSD card**. New card: open **Disk Utility**, select it, **Erase → MS-DOS (FAT)**, name it anything. (Never erase after it's been in the box — that wipes your captured games.)
2. Open **Terminal** (Cmd+Space, type `terminal`) and run, one line at a time:
   ```bash
   cd ~/Documents/"GitHub Repos"/smart-billiards
   python3 deploy/build_site.py
   ```
   `python3` is already on every Mac, nothing to install. This creates a folder **`www_sd/`** inside the repo.
3. Put the card in the Mac (card reader). In **Finder** it shows up like a USB stick.
4. Open the card, create a folder named exactly **`www`** (lowercase) on it.
5. Open the repo's **`www_sd/`** folder, select **everything inside it** (index.html, app.js, style.css, …) and copy it **into the card's `www` folder**.
6. Eject the card (Finder eject icon) and slide it into the box's card slot.

Final card layout:

```
/www/         index.html, app.js, api.js, style.css, icons, manifest
/shots/       (created automatically — captured states)
/logs/        (created automatically — game logs)
/models/      (created automatically — AI box object DB; optional TFLite model)
/audio/       (optional — spoken lines + sound effect WAVs, scripts/make_audio.sh)
```

### 2.7 Phone setup (nothing to install, ~2 min)

1. Power the box and pick **BILLIARD** on the boot menu (or just wait 45 s, it auto-picks).
2. On the phone: **Settings → Wi-Fi** → join **`SmartBilliards-CAM`**, password **`billiards123`**.
3. The phone will warn **"No Internet Connection"** — that is correct and expected (the box has no internet). Stay connected anyway.
4. Open **Safari** and type exactly: **`192.168.4.1`** → the app loads.
5. To make it feel like a real app: tap the **Share** button → **Add to Home Screen** → Add. From now on open it from the home screen icon, full-screen, no browser bar.

### 2.8 First-run check (~5 min)

1. In the app: **⚙ Settings tab → Run self-test**. Every line should be green. If one is red, its name tells you which part to check (SD = card seating, CAM = camera ribbon, …).
2. Clamp the box over the table (or hold it), then run **table calibration** once (see 3.2).
3. **Game tab → Start game**, wave a hand over the table (OLED: OBSTRUCTED), take it away and hold still for 2 s: chime + green flash + a new state in History. Setup complete.

### 2.9 (Optional, skip for normal use) Host the app on Neocities

Upload the contents of `site/` at neocities.org/dashboard (same flow as Dungeon Darts). The hosted copy runs in **demo mode** (bundled sample table images) so anyone can browse the UI without hardware. Real play always uses the copy served by the box itself (see 3.1).

### 2.10 Install troubleshooting

| Problem | Fix |
|---|---|
| No port in Tools → Port | Charge-only USB-C cable (most common cause) → swap cables; else double-press RESET and re-check |
| Upload stuck on "Connecting….." | Double-press RESET right before clicking Upload (bootloader mode) |
| Red error mentioning `PSRAM` | Tools → PSRAM must be **OPI PSRAM** |
| Compile error "No such file … .h" | A library from 2.3 is missing — redo 2.3, exact names, and accept the dependency popups |
| Compile error about **sketch too big** | Tools → Flash Size must be **8MB** |
| Safari can't reach `192.168.4.1` | Phone not on `SmartBilliards-CAM`; Wi-Fi auto-switched back to home network (join again, tell the phone to stay) |
| App loads but "demo mode" banner | The SD card `/www` folder is empty or the card isn't seated — redo 2.6 |

## 3. Daily use

### 3.0 Boot menu (pick a mode)

At power-on the box shows a mode menu on the OLED before anything else starts:

| Mode | What it is |
|------|------------|
| **1 BILLIARD** | The pool-table recorder: WiFi AP + web app + auto-capture (everything in this manual) |
| **2 COMPANION** | The Escape Game perception box: enrolls and recognizes objects held in front of the lens, drives the LED ring and spoken feedback for the escape game, and serves the `/escape/*` endpoints below. Full guide: `docs/ESCAPE_GAME.md` |
| **3 AI BOX** | The offline object-recognition box: teach it objects by holding them up, then it names what it sees (OLED + ring color + sound effect). No internet needed. See 3.6 |

Use the **side button** (D7):

- **Short press** (tap): switch between the three modes. The LED ring previews the highlighted mode (green = billiard, blue = companion, purple = AI box), so the menu works even with no OLED attached.
- **Long press** (hold ~1 s): validate the highlighted mode (confirmation chime + green flash), then the box boots into it.

To get back to the menu later: **hold the side button ~3 s** at any time in billiards mode and the box reboots into the menu. In companion mode, a long press does the same.

No press at all for **45 s** (bench testing with no button wired, or you walked away)? The box boots the highlighted mode by itself so it never gets stuck at the menu.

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

4. **Table corners (optional)**: after Finish, the wizard offers step 4: tap the 4 table corners on the photo (top-left, top-right, bottom-right, bottom-left). This unlocks **ball tracking with real positions**: every captured state gets colored dots on the photo in History (ball colors + positions), plus a **Table view** toggle showing the layout top-down on a table diagram with real millimeter coordinates. Without corners, dots still appear but only in photo pixels.

### 3.3 Mount warnings

If the box is tilted more than ~10° or the laser distance is outside 300–2500 mm, the LED ring pulses red, the OLED shows `CHECK MOUNT!`, the app shows a red banner, and captures pause. Re-clamp, then tap **Recalibrate** (banner or Settings).

### 3.4 Place mode (rebuild a layout)

1. History → open a game → open a state → **Place this layout**.
2. The live view appears with the saved photo as a semi-transparent ghost (opacity slider).
3. Move the balls to match. The box continuously compares the live view with the target; when the layout matches it plays a lock-in chime, turns the ring green, and the OLED shows `PLACE LOCKED!`.

### 3.5 The Remote (scoreboard + score buttons)

Flash `firmware/Remote_C6/Stage3_Score_Remote/Stage3_Score_Remote.ino` on the Remote (same Arduino IDE flow as the box, but board **XIAO_ESP32C6**, USB CDC On Boot Enabled, libraries: `U8g2` and `Keypad`).

Once powered, the Remote's OLED is a live scoreboard fed by the box over ESP-NOW: game timer, states captured, link status, and the score in big digits. The keypad keeps score **without any phone** (the box applies the bumps and the app just reflects them):

| Key | Action |
|---|---|
| `1` / `2` | P1 / P2 score **+1** |
| `4` / `5` | P1 / P2 score **−1** |
| `D` | **Undo** the last bump |
| `*` / `#` / other keys | Event to the app (Settings → events) |
| D1 side button | Event to the app |

The Remote buzzes when the box confirms a score change. Scoring keys only work while a game is active; start/end games from the app as usual.

Compatibility note: the box heartbeat grew score fields, so flash **box and Remote together**. An old Stage 1A Remote still works with the new box firmware for plain key events, it just shows no scoreboard.

### 3.6 AI Box mode (offline object recognition)

Pick **AI BOX** on the boot menu. Everything runs on the box, no internet needed:

1. **Teach it objects first.** Hold one object steady 20–40 cm in front of the lens. In the app (Live tab in AI mode), tap **Teach this object…** and type a name ("spoon", "red key"). Repeat for each object you want it to know (up to 24). The list shows everything taught; ✕ removes one.
2. **Recognize.** Hold any object up again. After ~1.5 s the box says what it sees: the OLED shows the name (or "unknown" + the color it saw), the LED ring lights in the object's color, and it plays a sound effect (found = happy, unknown = sad trombone-ish chime). You can also tap **Identify** in the app or short-press the side button.
3. **How it works:** the box remembers each taught object as a color + shape signature and matches what it sees against them. It recognizes **taught objects only**. Best results: matte objects with distinct colors/shapes, steady lighting, plain background.

Optional extras:

- **Sound effects:** the box plays `/audio/found.wav` and `/audio/unknown.wav` from the SD card if present (chime fallback otherwise). Generate them with `scripts/make_audio.sh` (see 3.5-era audio recipe in `docs/ESCAPE_GAME.md` §4).
- **Tier 2 (general classifier, stub):** `scripts/fetch_models.sh` downloads a MobileNet imagenet model for the SD card `/models/` folder. The box detects it at boot and reports it in telemetry as `present(stub)`; running it is future work and needs the `Arduino_TensorFlowLite` library. The built-in teach-and-recognize above needs none of this.

## 4. HTTP API reference

Served by the box on port 80 (MJPEG stream on port 81). The mock server (`vision/mock_camera_box.py`) implements the identical API for development.

| Endpoint | Method | Description |
|---|---|---|
| `/` , `/app.js`, … | GET | Static web app from SD `/www` |
| `/shots/<game>/<file>` | GET | Captured JPEG |
| `/stream` (port 81) | GET | MJPEG multipart stream (VGA ~10 fps) |
| `/telemetry` | GET | Active mode (`billiards`/`companion`), FSM state, mount/ToF/IMU, battery, score, place status |
| `/state/latest` | GET | Latest settled-state JPEG (`?json=1` → ball-position sidecar) |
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
| `/calibrate/corners` | POST | Calibration step 4 (optional): `{corners:[x0,y0,…,x3,y3]}` (160×120 px, TL TR BR BL) → homography px→mm |
| `/selftest` | GET | Stage 3 readiness check per subsystem |
| `/frame` | GET | Single VGA JPEG (legacy Python tracker endpoint) |
| `/escape/enroll` | POST | COMPANION only: `{name, timeout_ms?}` → enroll the held object, returns `{id, name, hue, area}` |
| `/escape/objects` | GET | COMPANION only: enrolled object list |
| `/escape/objects/<id>` | DELETE | COMPANION only: remove one object |
| `/escape/verify` | POST/GET | COMPANION only: `{judge, target, timeout_ms?}` arms judging; GET polls `{status, label, confidence}` |
| `/escape/ring` | POST | COMPANION only: `{pattern, rgb}` LED ring override |
| `/escape/baseline` | POST | COMPANION only: re-capture the empty-scene recognition baseline |
| `/ai/enroll` | POST | AI BOX only: `{name}` → teach the held object, returns `{id, name, hue, area}` |
| `/ai/objects` | GET | AI BOX only: taught object list |
| `/ai/objects/<id>` | DELETE | AI BOX only: remove one taught object |
| `/ai/recognize` | POST/GET | AI BOX only: POST identifies what's in view; GET returns the last result |
| `/ai/baseline` | POST | AI BOX only: re-capture the empty-scene baseline |

In COMPANION mode `/frame` and `/stream` are disabled (the escape judge owns the camera), and `/telemetry` gains an `escape` block (verify status, ring, object list). In AI BOX mode they are disabled for the same reason, and `/telemetry` gains an `ai` block (object count, last label/color/confidence).

## 5. Development without hardware (optional — not needed to use the box)

Only relevant if you want to change the app or firmware before the hardware is soldered. A fake "box" runs on the Mac and serves the identical API:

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

- **Escape Game / Companion mode** (landed, pending first compile + hardware): COMPANION boot mode runs the full escape box firmware (`escape.cpp` + `recognize.cpp`): object enrollment, camera judging, LED ring and spoken feedback, `/escape/*` endpoints, ESP-NOW `escape_protocol.h` link to the Stage 4 Remote sketch. Guide: `docs/ESCAPE_GAME.md`. Remaining: Arduino IDE compile pass, on-hardware tuning of the recognition thresholds (validated in the mock).
- **AI Object Recognition Box** (landed, pending first compile + hardware): AI BOX boot mode, fully offline teach-and-recognize (`ai_recognition.cpp`, `/ai/*` endpoints, web app AI panel). Tier 2 TFLite imagenet = documented stub (`scripts/fetch_models.sh`).
- **Stage 3 Score Remote** (landed, pending first compile + hardware): `firmware/Remote_C6/Stage3_Score_Remote/` — OLED scoreboard + score buttons with box-side scoring (see 3.5).
- **Real ball tracking** (basis landed, pending first compile + hardware): every captured state gets per-ball positions + colors on-box (`balltrack.cpp`, sidecar `state_XXXX.json`, History dots + top-down Table view, optional 4-corner homography for real mm). Remaining: split merged blobs into individual balls, pocket detection, real-table tuning.
