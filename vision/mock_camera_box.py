#!/usr/bin/env python3
"""
Smart Billiards — Mock Camera Box server
=========================================
Stand-in for the Stage3_CameraServer ESP32 firmware so the web app can be
built and tested before the hardware is soldered.

Serves the exact same HTTP API the firmware will serve:

    GET  /                      -> web app static files (../webapp)
    GET  /stream                -> MJPEG multipart stream (webcam or synthetic)
    GET  /state/latest          -> latest settled-state JPEG
    GET  /history               -> {"games": [...]}
    GET  /history?game=<id>     -> {"game": id, "states": [...]}
    GET  /shots/<game>/<file>   -> captured JPEG
    GET  /telemetry             -> JSON status (see TELEMETRY below)
    GET  /events                -> drain pending remote-key events
    POST /game/start            -> {} -> start a new game
    POST /game/end              -> {} -> end current game
    POST /command               -> {score:{p1,p2}} | {led_pattern,...} | {chime} ...
    POST /settings              -> {tof_margin_mm, motion_thresh, settle_frames}
    POST /place/target          -> {"state": "<url of state jpg>"}
    POST /place/clear           -> {} -> leave place mode
    POST /mount/recalibrate     -> {} -> re-learn table distance reference

Usage:
    python mock_camera_box.py                 # webcam on port 8080
    python mock_camera_box.py --synthetic     # generated pool table, no webcam
    python mock_camera_box.py --port 9000

Requirements: opencv-python numpy  (repo .venv: ../.venv/bin/python)
"""

import argparse
import io
import json
import math
import os
import random
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse, parse_qs

import cv2
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
WEBAPP_DIR = os.path.normpath(os.path.join(HERE, "..", "webapp"))
DATA_DIR = os.path.join(HERE, "mockdata")
SHOTS_DIR = os.path.join(DATA_DIR, "shots")
LOGS_DIR = DATA_DIR  # <game>.jsonl files live next to shots/

# FSM tuning (mirrors firmware defaults; changeable via POST /settings)
SETTINGS = {
    "tof_margin_mm": 150,      # ToF reading this much below table dist = obstructed
    "motion_thresh": 60,       # changed-pixel count on 160x120 gray = motion
    "settle_frames": 10,       # consecutive still+clear frames at 5fps = 2 s
    "obstruct_frac": 0.35,     # fraction of changed pixels = person, not balls
}

FSM_IDLE = "IDLE"
FSM_OBSTRUCTED = "OBSTRUCTED"
FSM_MOVING = "MOVING"
FSM_SETTLING = "SETTLING"
FSM_SETTLED = "SETTLED"


# ── Synthetic pool-table scene (no webcam needed) ────────────────────────────
class SyntheticScene:
    """Draws a top-down pool table. Balls move on a script so the FSM cycles:
    ~10 s still, a ball jumps (MOTION), settles, gets captured, repeat.
    A dark 'hand' blob appears every ~25 s (OBSTRUCTED)."""

    W, H = 640, 480

    def __init__(self):
        self.t0 = time.time()
        self.rng = random.Random(7)
        # (x, y, r, bgr) balls
        self.balls = [
            [320, 240, 14, (255, 255, 255)],   # cue
            [400, 200, 14, (0, 220, 220)],     # yellow-ish
            [430, 260, 14, (0, 0, 220)],       # red
            [370, 300, 14, (255, 0, 0)],       # blue
            [460, 170, 14, (0, 0, 0)],         # 8-ball
        ]
        self.last_move = time.time()
        self.last_hand = time.time()
        self.hand_until = 0

    def step(self):
        now = time.time()
        # move a random ball every 8-12 s
        if now - self.last_move > self.rng.uniform(8, 12):
            b = self.rng.choice(self.balls)
            b[0] = int(np.clip(b[0] + self.rng.randint(-120, 120), 60, self.W - 60))
            b[1] = int(np.clip(b[1] + self.rng.randint(-80, 80), 60, self.H - 60))
            self.last_move = now
        # fake hand over the table every ~25 s for 3 s
        if now - self.last_hand > 25:
            self.hand_until = now + 3
            self.last_hand = now

    def frame(self):
        self.step()
        img = np.zeros((self.H, self.W, 3), np.uint8)
        img[:] = (30, 90, 30)                       # rails (dark green)
        cv2.rectangle(img, (40, 40), (self.W - 40, self.H - 40), (60, 140, 60), -1)  # felt
        for cx, cy in [(40, 40), (self.W // 2, 36), (self.W - 40, 40),
                       (40, self.H - 40), (self.W // 2, self.H - 36), (self.W - 40, self.H - 40)]:
            cv2.circle(img, (cx, cy), 22, (10, 10, 10), -1)   # pockets
        for x, y, r, c in self.balls:
            cv2.circle(img, (x, y), r, c, -1)
            cv2.circle(img, (x - 4, y - 4), 3, (255, 255, 255), -1)  # highlight
        if time.time() < self.hand_until:           # hand blob = obstruction
            cv2.ellipse(img, (self.W // 2, self.H // 3), (150, 90), 20, 0, 360, (60, 60, 70), -1)
        noise = np.random.randint(-4, 5, img.shape, np.int16)
        return np.clip(img.astype(np.int16) + noise, 0, 255).astype(np.uint8)


# ── Shared state ──────────────────────────────────────────────────────────────
class BoxState:
    def __init__(self, synthetic: bool):
        self.lock = threading.Lock()
        self.synthetic = synthetic
        self.scene = SyntheticScene() if synthetic else None
        self.cap = None if synthetic else cv2.VideoCapture(0)
        if self.cap is not None and not self.cap.isOpened():
            print("[mock] webcam not available, falling back to synthetic scene")
            self.synthetic, self.cap, self.scene = True, None, SyntheticScene()

        self.latest_jpeg = None        # bytes for /stream
        self.prev_gray = None          # 160x120 gray for diff
        self.fsm = FSM_IDLE
        self.still_count = 0
        self.cooldown_until = 0

        self.game = None               # {"id","started","p1","p2"}
        self.state_counter = 0
        self.latest_state_url = None

        self.place = {"active": False, "target": None, "target_gray": None, "diff": 0.0, "locked": False}
        self.events = []               # simulated remote keypresses etc.
        self.battery_pct = 100.0
        self.t0 = time.time()
        self.table_dist_mm = 815       # learned reference
        self.running = True

    # ---- camera + FSM loop (background thread) ----
    def grab_frame(self):
        if self.synthetic:
            return self.scene.frame()
        ok, frame = self.cap.read()
        if not ok:
            time.sleep(0.05)
            return None
        return frame

    def loop(self):
        period = 1.0 / 5.0  # 5 fps, same as firmware target
        while self.running:
            t_start = time.time()
            frame = self.grab_frame()
            if frame is not None:
                gray = cv2.resize(cv2.cvtColor(frame, cv2.COLOR_BGR2GRAY), (160, 120))
                self.update_fsm(frame, gray)
                ok, jpg = cv2.imencode(".jpg", frame, [cv2.IMWRITE_JPEG_QUALITY, 80])
                if ok:
                    with self.lock:
                        self.latest_jpeg = jpg.tobytes()
                self.update_place(gray)
            # fake battery drain ~1 %/min
            self.battery_pct = max(5, 100 - (time.time() - self.t0) / 60.0)
            time.sleep(max(0, period - (time.time() - t_start)))

    def update_fsm(self, frame, gray):
        with self.lock:
            game_active = self.game is not None
        if not game_active:
            self.fsm = FSM_IDLE
            self.prev_gray = gray
            return

        motion = 0
        frac = 0.0
        if self.prev_gray is not None:
            diff = cv2.absdiff(gray, self.prev_gray)
            _, thresh = cv2.threshold(diff, 18, 255, cv2.THRESH_BINARY)
            changed = int(np.count_nonzero(thresh))  # noise-robust: only pixels >18 delta
            frac = changed / thresh.size
            motion = changed
        self.prev_gray = gray

        obstructed = frac > SETTINGS["obstruct_frac"]
        moving = motion > SETTINGS["motion_thresh"] and not obstructed

        now = time.time()
        if now < self.cooldown_until:
            self.fsm = FSM_MOVING if moving else self.fsm
            self.still_count = 0
            return

        if obstructed:
            self.fsm, self.still_count = FSM_OBSTRUCTED, 0
        elif moving:
            self.fsm, self.still_count = FSM_MOVING, 0
        else:
            self.still_count += 1
            if self.still_count >= SETTINGS["settle_frames"]:
                self.capture_state(frame)
                self.still_count = 0
                self.cooldown_until = now + 3.0
                self.fsm = FSM_SETTLED
            else:
                self.fsm = FSM_SETTLING

    def capture_state(self, frame):
        with self.lock:
            g = self.game
        if g is None:
            return
        self.state_counter += 1
        fname = f"state_{self.state_counter:04d}.jpg"
        gdir = os.path.join(SHOTS_DIR, g["id"])
        os.makedirs(gdir, exist_ok=True)
        ok, jpg = cv2.imencode(".jpg", frame, [cv2.IMWRITE_JPEG_QUALITY, 92])
        if ok:
            with open(os.path.join(gdir, fname), "wb") as f:
                f.write(jpg.tobytes())
        entry = {"file": fname, "epoch": time.time(),
                 "url": f"/shots/{g['id']}/{fname}"}
        with open(os.path.join(LOGS_DIR, f"{g['id']}.jsonl"), "a") as f:
            f.write(json.dumps({"type": "state", **entry}) + "\n")
        with self.lock:
            self.latest_state_url = entry["url"]
        print(f"[mock] captured {entry['url']}")

    def update_place(self, gray):
        with self.lock:
            p = self.place
        if not p["active"] or p["target_gray"] is None:
            return
        diff = cv2.absdiff(gray, p["target_gray"])
        d = float(diff.mean()) / 255.0
        was_locked = p["locked"]
        with self.lock:
            self.place["diff"] = round(d, 4)
            self.place["locked"] = d < 0.05
        if self.place["locked"] and not was_locked:
            self.push_event({"type": "place_locked", "target": p["target"]})
            print("[mock] PLACE LOCKED (chime + green ring on hardware)")

    # ---- helpers ----
    def push_event(self, ev):
        with self.lock:
            self.events.append({**ev, "epoch": time.time()})

    def telemetry(self):
        with self.lock:
            g = dict(self.game) if self.game else None
            place = {k: v for k, v in self.place.items() if k != "target_gray"}
            fsm = self.fsm
            counter = self.state_counter
        obstructed = fsm == FSM_OBSTRUCTED
        dist = 400 if obstructed else self.table_dist_mm + random.randint(-4, 4)
        pitch = -89.5 + random.uniform(-0.4, 0.4)
        roll = random.uniform(-0.4, 0.4)
        flat_ok = abs(pitch + 90) < 10 and abs(roll) < 10
        tel = {
            "fw": "stage3-mock",
            "fsm": fsm,
            "states_captured": counter,
            "latest_state": self.latest_state_url,
            "imu": {"pitch_deg": round(pitch, 1), "roll_deg": round(roll, 1), "flat_ok": flat_ok},
            "tof": {"dist_mm": dist, "table_dist_mm": self.table_dist_mm,
                    "clear_ok": not obstructed},
            "mount_ok": flat_ok and 300 <= self.table_dist_mm <= 2500,
            "battery": {"pct": round(self.battery_pct, 1), "v_mv": int(3300 + self.battery_pct * 9)},
            "place": place,
            "game": None,
        }
        if g:
            tel["game"] = {"active": True, "id": g["id"], "p1": g["p1"], "p2": g["p2"],
                           "started_epoch": g["started"],
                           "elapsed_s": int(time.time() - g["started"])}
        return tel


BOX = None  # set in main()


# ── HTTP handler ──────────────────────────────────────────────────────────────
class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):  # quieter logs
        if "/telemetry" not in (args[0] if args else ""):
            super().log_message(fmt, *args)

    # -- helpers --
    def _send(self, code, body=b"", ctype="text/plain", extra=None):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Access-Control-Allow-Origin", "*")
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        if body:
            self.wfile.write(body)

    def _json(self, obj, code=200):
        self._send(code, json.dumps(obj).encode(), "application/json")

    def _body_json(self):
        n = int(self.headers.get("Content-Length", 0))
        if not n:
            return {}
        try:
            return json.loads(self.rfile.read(n).decode() or "{}")
        except json.JSONDecodeError:
            return {}

    def _serve_file(self, path, ctype):
        if not os.path.isfile(path):
            return self._send(404, b"not found")
        with open(path, "rb") as f:
            self._send(200, f.read(), ctype)

    # -- GET --
    def do_GET(self):
        u = urlparse(self.path)
        path, q = u.path, parse_qs(u.query)

        if path == "/stream":
            return self._mjpeg()
        if path == "/telemetry":
            return self._json(BOX.telemetry())
        if path == "/frame":  # legacy Python tracker endpoint
            with BOX.lock:
                jpg = BOX.latest_jpeg
            if not jpg:
                return self._send(503, b"no frame yet")
            return self._send(200, jpg, "image/jpeg")
        if path == "/state/latest":
            if not BOX.latest_state_url:
                return self._send(404, b"no state captured yet")
            return self._serve_shot(BOX.latest_state_url)
        if path == "/history":
            game = q.get("game", [None])[0]
            return self._history(game)
        if path == "/events":
            with BOX.lock:
                ev, BOX.events = BOX.events, []
            return self._json({"events": ev})
        if path == "/selftest":
            with BOX.lock:
                have_frame = BOX.latest_jpeg is not None
            rw = False
            try:
                os.makedirs(DATA_DIR, exist_ok=True)
                p = os.path.join(DATA_DIR, ".selftest")
                with open(p, "wb") as f:
                    f.write(b"\xa5" * 64)
                with open(p, "rb") as f:
                    rw = f.read(64) == b"\xa5" * 64
                os.remove(p)
            except OSError:
                pass
            checks = {"camera_gray_mode": have_frame, "camera_jpeg_mode": have_frame,
                      "sd_read_write": rw, "tof_ok": True, "tof_dist_mm": BOX.table_dist_mm,
                      "mpu_ok": True, "tilt_deg": 0.5, "oled_ok": True, "amp_ok": True,
                      "free_psram": 8000000, "calibration_loaded":
                      os.path.isfile(os.path.join(DATA_DIR, "calib.json"))}
            return self._json({"pass": all(checks[k] for k in
                               ("camera_gray_mode", "camera_jpeg_mode", "sd_read_write",
                                "tof_ok", "mpu_ok", "oled_ok")),
                               "checks": checks})
        if path.startswith("/shots/"):
            return self._serve_shot(path)
        # static web app
        return self._static(path)

    def _serve_shot(self, url_path):
        rel = url_path[len("/shots/"):]
        safe = os.path.normpath(os.path.join(SHOTS_DIR, rel))
        if not safe.startswith(SHOTS_DIR):
            return self._send(403, b"forbidden")
        self._serve_file(safe, "image/jpeg")

    def _static(self, path):
        if path == "/":
            path = "/index.html"
        safe = os.path.normpath(os.path.join(WEBAPP_DIR, path.lstrip("/")))
        if not safe.startswith(WEBAPP_DIR):
            return self._send(403, b"forbidden")
        ctype = {".html": "text/html", ".js": "text/javascript", ".css": "text/css",
                 ".json": "application/json", ".webmanifest": "application/manifest+json",
                 ".png": "image/png", ".jpg": "image/jpeg", ".svg": "image/svg+xml",
                 ".ico": "image/x-icon"}.get(os.path.splitext(safe)[1], "application/octet-stream")
        self._serve_file(safe, ctype)

    def _history(self, game):
        if game:
            logf = os.path.join(LOGS_DIR, f"{game}.jsonl")
            if not os.path.isfile(logf):
                return self._json({"game": game, "states": []})
            states, started, ended = [], None, None
            with open(logf) as f:
                for line in f:
                    try:
                        e = json.loads(line)
                    except json.JSONDecodeError:
                        continue
                    if e.get("type") == "state":
                        states.append({"file": e["file"], "epoch": e["epoch"], "url": e["url"]})
                    elif e.get("type") == "start":
                        started = e.get("epoch")
                    elif e.get("type") == "end":
                        ended = e.get("epoch")
            return self._json({"game": game, "started": started, "ended": ended, "states": states})
        games = []
        for f in sorted(os.listdir(LOGS_DIR)):
            if f.endswith(".jsonl"):
                gid = f[:-6]
                states = sum(1 for line in open(os.path.join(LOGS_DIR, f))
                             if '"type": "state"' in line)
                games.append({"id": gid, "states": states,
                              "active": BOX.game is not None and BOX.game["id"] == gid})
        return self._json({"games": games})

    def _mjpeg(self):
        self.send_response(200)
        boundary = "frame"
        self.send_header("Content-Type", f"multipart/x-mixed-replace; boundary={boundary}")
        self.send_header("Cache-Control", "no-cache")
        self.send_header("Access-Control-Allow-Origin", "*")
        self.end_headers()
        try:
            while True:
                with BOX.lock:
                    jpg = BOX.latest_jpeg
                if jpg:
                    self.wfile.write(f"--{boundary}\r\nContent-Type: image/jpeg\r\n"
                                     f"Content-Length: {len(jpg)}\r\n\r\n".encode() + jpg + b"\r\n")
                time.sleep(1.0 / 10)  # 10 fps out
        except (BrokenPipeError, ConnectionResetError):
            pass

    # -- POST --
    def do_POST(self):
        u = urlparse(self.path)
        body = self._body_json()

        if u.path == "/game/start":
            gid = time.strftime("%Y-%m-%d_%H%M%S")
            with BOX.lock:
                BOX.game = {"id": gid, "started": time.time(), "p1": 0, "p2": 0}
                BOX.state_counter = 0
                BOX.fsm = FSM_MOVING
            with open(os.path.join(LOGS_DIR, f"{gid}.jsonl"), "a") as f:
                f.write(json.dumps({"type": "start", "epoch": time.time()}) + "\n")
            print(f"[mock] game started: {gid}")
            return self._json({"ok": True, "game": gid})

        if u.path == "/game/end":
            with BOX.lock:
                g = BOX.game
                BOX.game = None
                BOX.fsm = FSM_IDLE
                BOX.place.update({"active": False, "target": None, "target_gray": None, "locked": False})
            if g:
                with open(os.path.join(LOGS_DIR, f"{g['id']}.jsonl"), "a") as f:
                    f.write(json.dumps({"type": "end", "epoch": time.time(),
                                        "p1": g["p1"], "p2": g["p2"]}) + "\n")
                print(f"[mock] game ended: {g['id']} ({g['p1']}-{g['p2']})")
            return self._json({"ok": True})

        if u.path == "/command":
            with BOX.lock:
                if "score" in body and BOX.game:
                    BOX.game["p1"] = int(body["score"].get("p1", BOX.game["p1"]))
                    BOX.game["p2"] = int(body["score"].get("p2", BOX.game["p2"]))
            print(f"[mock] command: {body}")
            return self._json({"ok": True})

        if u.path == "/settings":
            for k in SETTINGS:
                if k in body:
                    try:
                        SETTINGS[k] = type(SETTINGS[k])(body[k])
                    except (ValueError, TypeError):
                        pass
            print(f"[mock] settings: {SETTINGS}")
            return self._json({"ok": True, "settings": SETTINGS})

        if u.path == "/place/target":
            url = body.get("state", "")
            rel = url[len("/shots/"):] if url.startswith("/shots/") else None
            path = os.path.normpath(os.path.join(SHOTS_DIR, rel)) if rel else None
            if not path or not path.startswith(SHOTS_DIR) or not os.path.isfile(path):
                return self._json({"ok": False, "error": "state not found"}, 404)
            img = cv2.imread(path)
            gray = cv2.resize(cv2.cvtColor(img, cv2.COLOR_BGR2GRAY), (160, 120))
            with BOX.lock:
                BOX.place.update({"active": True, "target": url,
                                  "target_gray": gray, "locked": False, "diff": 1.0})
            print(f"[mock] place target: {url}")
            return self._json({"ok": True})

        if u.path == "/place/clear":
            with BOX.lock:
                BOX.place.update({"active": False, "target": None, "target_gray": None, "locked": False})
            return self._json({"ok": True})

        if u.path == "/mount/recalibrate":
            BOX.table_dist_mm = 815 + random.randint(-30, 30)
            print(f"[mock] recalibrated table_dist_mm={BOX.table_dist_mm}")
            return self._json({"ok": True, "table_dist_mm": BOX.table_dist_mm})

        if u.path == "/calibrate/start":
            with BOX.lock:
                BOX.calib = {"baseline_gray": None, "balls": [], "cloth": None}
            # grab a color frame for cloth stats + a gray baseline
            frame = BOX.grab_frame()
            if frame is None:
                return self._json({"ok": False, "error": "no frame"}, 400)
            hsv = cv2.cvtColor(frame, cv2.COLOR_BGR2HSV)
            h, w = hsv.shape[:2]
            center = hsv[h // 5: h * 4 // 5, w // 5: w * 4 // 5]
            ch, cs, cv_ = (int(x) for x in center.reshape(-1, 3).mean(axis=0))
            gray = cv2.resize(cv2.cvtColor(frame, cv2.COLOR_BGR2GRAY), (160, 120))
            with BOX.lock:
                BOX.calib["baseline_gray"] = gray
                BOX.calib["cloth"] = {"h": ch, "s": cs, "v": cv_, "luma": int(gray.mean())}
            BOX.table_dist_mm = 815 + random.randint(-10, 10)
            return self._json({"ok": True, "step": 1, "tilt_deg": 0.6,
                               "table_dist_mm": BOX.table_dist_mm,
                               "cloth": BOX.calib["cloth"],
                               "next": "place ONE ball at the table center, then POST /calibrate/ball"})

        if u.path == "/calibrate/ball":
            calib = getattr(BOX, "calib", None)
            if not calib or calib.get("baseline_gray") is None:
                return self._json({"ok": False, "error": "run /calibrate/start first"}, 400)
            # force a ball move so the diff has a blob to find (mock helper)
            if BOX.synthetic:
                BOX.scene.last_move = 0
            frame = BOX.grab_frame()
            gray = cv2.resize(cv2.cvtColor(frame, cv2.COLOR_BGR2GRAY), (160, 120))
            diff = cv2.absdiff(gray, calib["baseline_gray"])
            _, th = cv2.threshold(diff, 18, 255, cv2.THRESH_BINARY)
            n, labels, stats, cents = cv2.connectedComponentsWithStats(th, 8)
            best, best_area = None, 0
            for i in range(1, n):
                x, y, bw, bh, area = (int(v) for v in stats[i])
                fill = area / float(bw * bh)
                aspect = bw / float(bh)
                if area > best_area and 15 <= area <= 3000 and fill > 0.45 and 0.6 < aspect < 1.7:
                    best, best_area = (x, y, bw, bh, cents[i]), area
            if best is None:
                return self._json({"ok": False, "error": "no ball found",
                                   "hint": "place exactly ONE ball near the table center"}, 400)
            x, y, bw, bh, cent = best
            hsv = cv2.cvtColor(frame, cv2.COLOR_BGR2HSV)
            fx, fy = int(cent[0] * frame.shape[1] / 160), int(cent[1] * frame.shape[0] / 120)
            r = max(2, int(math.sqrt(best_area / math.pi)))
            region = hsv[max(0, fy - r): fy + r, max(0, fx - r): fx + r]
            bh_, bs_, bv_ = (int(v) for v in region.reshape(-1, 3).mean(axis=0))
            radius = int(math.sqrt(best_area / math.pi))
            with BOX.lock:
                calib["balls"].append({"area_px": best_area, "radius_px": radius,
                                       "hsv": [bh_, bs_, bv_]})
                sample = len(calib["balls"])
            return self._json({"ok": True, "step": 2, "sample": sample,
                               "ball": {"area_px": best_area, "radius_px": radius,
                                        "center": [int(cent[0]), int(cent[1])],
                                        "hsv": [bh_, bs_, bv_]},
                               "next": "repeat or POST /calibrate/finish"})

        if u.path == "/calibrate/finish":
            calib = getattr(BOX, "calib", None)
            if not calib or not calib.get("balls"):
                return self._json({"ok": False, "error": "need at least one ball sample (step 2)"}, 400)
            radii = sorted(b["radius_px"] for b in calib["balls"])
            radius = radii[len(radii) // 2]
            area = math.pi * radius * radius
            thresh = int(min(400, max(15, area * 0.35)))
            SETTINGS["motion_thresh"] = thresh
            os.makedirs(DATA_DIR, exist_ok=True)
            with open(os.path.join(DATA_DIR, "calib.json"), "w") as f:
                json.dump({"version": 1, "table_dist_mm": BOX.table_dist_mm,
                           "ball_radius_px": radius, "ball_area_px": int(area),
                           "balls_sampled": len(calib["balls"]),
                           "motion_thresh": thresh, "exposure_locked": True}, f, indent=2)
            return self._json({"ok": True, "step": 3,
                               "applied": {"motion_thresh": thresh, "ball_radius_px": radius,
                                           "exposure_locked": True, "aec_value": 300},
                               "saved": "mockdata/calib.json"})

        return self._send(404, b"unknown endpoint")


def main():
    global BOX
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--synthetic", action="store_true",
                    help="use a generated pool-table scene instead of the webcam")
    args = ap.parse_args()

    os.makedirs(SHOTS_DIR, exist_ok=True)
    BOX = BoxState(synthetic=args.synthetic)
    t = threading.Thread(target=BOX.loop, daemon=True)
    t.start()

    srv = ThreadingHTTPServer(("0.0.0.0", args.port), Handler)
    print(f"[mock] Camera Box mock on http://localhost:{args.port} "
          f"({'synthetic scene' if BOX.synthetic else 'webcam'})")
    print(f"[mock] web app served at http://localhost:{args.port}/")
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        BOX.running = False


if __name__ == "__main__":
    main()
