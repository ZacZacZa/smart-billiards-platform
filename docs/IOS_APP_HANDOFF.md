# iOS App Handoff Prompt

Paste this into a fresh Claude Code session to start the iOS app phase.

---

```
We're starting the iOS app phase of my Smart Billiards & Interactive Vision Game Platform project. The hardware design, ESP32 firmware, and a Stage 3 Camera Box server + PWA are already built. Now I want a native iOS app.

PROJECT CONTEXT
- Repo: /Users/zrenault/Documents/GitHub Repos/smart-billiards (GitHub: ZacZacZa/smart-billiards-platform)
- Read these first, in this order:
  1. README.md (repo root) — full system overview
  2. docs/SOFTWARE_MANUAL.md — Stage 3 software: Camera Box HTTP API, MJPEG stream, calibration wizard, capture FSM, SD folder layout
  3. webapp/api.js — the existing client for the box API (the iOS app should consume the SAME API)
- Full hardware spec + Stage 1/2 firmware: https://docs.google.com/document/d/1Fn7xkwL-mkdPCTcZpNc21cy3QYZQW9iTvatlQCtvz3M/edit
- Assembly deck: https://docs.google.com/presentation/d/1iN5WvocQ2NHcRsU2QbhhD1iWUonvbamrFG-nSjXtbwI/edit

HARDWARE (designed + documented, not yet soldered)
- Camera Box: XIAO ESP32-S3 Sense (OV5640 camera, VL53L1X ToF, MPU6050, WS2812B ring, MAX98357A speaker, MicroSD, SH1106 OLED)
- Wireless Remote: XIAO ESP32-C6 (keypad, PN532 NFC, OLED, haptic motor) — talks to Camera Box via ESP-NOW

EXISTING STAGE 3 SOFTWARE (already in repo, do not reinvent)
- Camera Box hosts SoftAP "SmartBilliards-CAM" at 192.168.4.1
- HTTP REST API on port 80, MJPEG stream on port 81 (separate httpd instance)
- Endpoints include /frame, /calibrate/start|ball|finish, /selftest, shot capture to /shots/<game>/
- Capture FSM already on the box: ToF obstruction detect + frame-diff motion/settling detect → auto-captures UXGA JPEG when the table is clear and all balls are still for 2s
- Mock server for development without hardware: vision/mock_camera_box.py --synthetic (port 8080, identical API)
- A PWA web app (webapp/) already consumes this API — the iOS app replaces/extends it natively

WHAT WE'RE BUILDING NOW
A native iOS app (Swift/SwiftUI), primary target iPhone SE 2022 (4.7", 750x1334) but adaptive to other iPhones:
- Connects to the Camera Box SoftAP and talks to the existing REST + MJPEG API
- Live view of the table via the MJPEG stream
- Game control: start/stop game, view auto-captured settled-table shots, shot history
- On-device analysis where it makes sense (Vision framework for person/ball detection), matching what the PWA does
- Later: ball position tracking, homography from table corners, game logic, multi-game modes

START BY
1. Reading the three repo docs listed above
2. Proposing the iOS app architecture (project structure, MJPEG client approach, how to structure against the existing API + mock so it's testable without hardware)
3. Discuss the approach with me BEFORE writing code

Style: casual, no emojis, no em dashes.
```

---

## Notes for the iOS session (not part of the prompt)

- Firmware is NOT compile-tested yet (no local arduino-cli). First compile: Arduino IDE, board XIAO_ESP32S3, OPI PSRAM enabled.
- Hardware is not soldered. All on-hardware verification pending. The mock server is the dev target until then.
- Earlier on 2026-12-30 a PWA was chosen over native iOS; user then asked for native iOS. The PWA stays as the demo/Neocities fallback.
