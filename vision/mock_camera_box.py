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

    Escape mode (mirrors firmware /escape/* endpoints):
    POST /escape/enroll         -> {"name"} -> enroll held-up object, returns id+hue
    GET  /escape/objects        -> {"objects": [{id,name,hue,area}]}
    DELETE /escape/objects/<id> -> remove enrolled object
    POST /escape/verify         -> {"judge":"color|object|imagenet","target","timeout_ms"}
    GET  /escape/verify         -> {"status","label","confidence","judge","target"}
    POST /escape/ring           -> {"pattern","rgb":[r,g,b]}
    POST /escape/baseline       -> {} -> re-capture empty-scene reference
    POST /escape/plant_object   -> {"bgr":[b,g,r],"shape","label"} (dev: hold object up)
    POST /escape/remove_object  -> {} (dev: take object away)

    AI recognition box (mirrors firmware /ai/* endpoints):
    POST /ai/enroll             -> {"name"} -> teach the held-up object
    GET  /ai/objects            -> {"objects": [{id,name,hue,area}]}
    DELETE /ai/objects/<id>     -> remove taught object
    POST /ai/recognize          -> identify what's in view -> {label,color,confidence,found}
    GET  /ai/recognize          -> last result
    POST /ai/baseline           -> {} -> re-capture empty-scene reference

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

# ── Escape mode recognition tunables ─────────────────────────────────────────
# KEEP IN SYNC with firmware recognize.cpp — same math, same constants, so
# thresholds tuned here mean the same thing on hardware. All vision math runs
# on a 160x120 frame (QQVGA), same as the box.
ESCAPE = {
    "diff_thresh": 25,       # max per-channel (chroma+luma) absdiff vs baseline
    "open_kernel": 5,        # morphological open kxk: detaches background blobs
                             # touching the object (a 1-2 px bridge would merge and
                             # corrupt the shape signature) and erases speckles
    "min_blob_area": 250,    # px at 160x120 — smaller blobs are noise
    "hist_bins": 18,         # hue bins of 10 (OpenCV hue scale 0-179)
    "sat_min": 40,           # ignore near-gray pixels in the hue histogram
    "val_min": 40,           # ignore near-black pixels in the hue histogram
    # score = 1 - (hist_w*hist_dist + hu2_w*min(hu2_dist/1.5,1)
    #              + ext_w*min(ext_dist/0.15,1) + area_w*min(area_dist/0.3,1))
    # hu2 uses only the FIRST TWO log-Hu moments: high-order moments swing wildly
    # under pixel noise; with the 5x5 open the first two are rock stable (0.0
    # same-shape, 1.4-3.3 across shapes in the synthetic scenes).
    "hist_weight": 0.44,
    "hu2_weight": 0.32,
    "ext_weight": 0.14,      # extent (fill ratio) separates disc vs square well
    "area_weight": 0.10,
    "match_min_conf": 0.62,  # below this, identify returns None ("unknown")
}

# Color judge table, OpenCV hue scale 0-179 (mirrors ESC_COLOR_TABLE in firmware)
ESC_COLOR_RANGES = {
    "red":    [(0, 10), (170, 179)],
    "orange": [(11, 22)],
    "yellow": [(23, 35)],
    "green":  [(36, 85)],
    "blue":   [(86, 130)],
    "purple": [(131, 165)],
}


def ball_color_name(bgr):
    """BGR tuple → color name. Mirrors btColorName() in balltrack.cpp."""
    b, g, r = (int(c) for c in bgr[:3])
    mx, mn = max(r, g, b), min(r, g, b)
    d = mx - mn
    v = mx
    s = 0 if mx == 0 else round(d / mx * 255)
    if d == 0:
        h = -1
    else:
        if mx == r:
            hue = 60 * (((g - b) / d) % 6)
        elif mx == g:
            hue = 60 * ((b - r) / d + 2)
        else:
            hue = 60 * ((r - g) / d + 4)
        h = int(hue / 2) % 180
    if v < 60:
        return "black"
    if s < 45:
        return "white" if v > 150 else "gray"
    if h < 0:
        return "unknown"
    for name, ranges in ESC_COLOR_RANGES.items():
        if any(lo <= h <= hi for lo, hi in ranges):
            return name
    return "pink"

ESCAPE_DB_DIR = os.path.join(DATA_DIR, "escape")
ESCAPE_DB_PATH = os.path.join(ESCAPE_DB_DIR, "objects.jsonl")
AI_DB_DIR = os.path.join(DATA_DIR, "ai")
AI_DB_PATH = os.path.join(AI_DB_DIR, "objects.jsonl")

# Judge types / verify status strings mirror escape_protocol.h
ESC_JUDGE_COLOR, ESC_JUDGE_OBJECT, ESC_JUDGE_IMAGENET = "color", "object", "imagenet"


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
        # escape dev helper: a fake object "held in front of the camera"
        self.planted = None  # {"bgr": (b,g,r), "shape": "circle"|"square"|"triangle"}

    def render_baseline(self):
        """Frame with no planted object and no hand — the empty-scene reference."""
        planted, hand = self.planted, self.hand_until
        self.planted, self.hand_until = None, 0
        img = self.frame()
        self.planted, self.hand_until = planted, hand
        return img

    def step(self):
        now = time.time()
        # move a random ball every 8-12 s
        # (suppressed while an escape object is planted: escape mode simulates a
        # static room — wandering balls next to the object would merge into its
        # diff blob and corrupt the shape signature)
        if not self.planted and now - self.last_move > self.rng.uniform(8, 12):
            b = self.rng.choice(self.balls)
            b[0] = int(np.clip(b[0] + self.rng.randint(-120, 120), 60, self.W - 60))
            b[1] = int(np.clip(b[1] + self.rng.randint(-80, 80), 60, self.H - 60))
            self.last_move = now
        # fake hand over the table every ~25 s for 3 s
        # (suppressed while an escape object is planted: the hand blob is a
        # billiards-mode obstruction and would win "largest blob" vs the plant)
        if not self.planted and now - self.last_hand > 25:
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
        if self.planted:                            # fake held-up object, center frame
            cx, cy = self.W // 2, self.H // 2
            bgr = tuple(int(v) for v in self.planted["bgr"])
            shape = self.planted["shape"]
            if shape == "square":
                cv2.rectangle(img, (cx - 80, cy - 80), (cx + 80, cy + 80), bgr, -1)
            elif shape == "triangle":
                pts = np.array([(cx, cy - 90), (cx - 85, cy + 70), (cx + 85, cy + 70)], np.int32)
                cv2.fillPoly(img, [pts], bgr)
            else:
                cv2.circle(img, (cx, cy), 85, bgr, -1)
            cv2.circle(img, (cx - 25, cy - 25), 10, (255, 255, 255), -1)  # highlight
        if time.time() < self.hand_until:           # hand blob = obstruction
            cv2.ellipse(img, (self.W // 2, self.H // 3), (150, 90), 20, 0, 360, (60, 60, 70), -1)
        noise = np.random.randint(-4, 5, img.shape, np.int16)
        return np.clip(img.astype(np.int16) + noise, 0, 255).astype(np.uint8)


# ── Escape recognition engine ────────────────────────────────────────────────
# Same algorithm as firmware/CameraBox_S3/Stage3_CameraServer/recognize.cpp:
# baseline diff -> largest blob -> 18-bin hue histogram + 7 Hu moments ->
# nearest-enrolled-object by combined color/shape distance.

def esc_gray(frame_bgr):
    return cv2.resize(cv2.cvtColor(frame_bgr, cv2.COLOR_BGR2GRAY), (160, 120))


def esc_small(frame_bgr):
    """160x120 color frame — the escape baseline is stored in color."""
    return cv2.resize(frame_bgr, (160, 120))


def esc_extract_signature(frame_bgr, baseline_bgr):
    """Returns (signature, blob_mask) or (None, None) if no object blob found.

    baseline_bgr is the 160x120 empty scene in COLOR (esc_small), and the diff
    is max per-channel absdiff. Chroma, not luma-only: colored props can be
    luma-identical to the background (a red disc reads ~88 gray on ~107 gray
    felt and a luma diff of 25 would never see it). Firmware recognize.cpp
    mirrors this exactly.
    """
    small = esc_small(frame_bgr)
    diff = np.max(np.abs(small.astype(np.int16) - baseline_bgr.astype(np.int16)),
                  axis=2).astype(np.uint8)
    _, mask = cv2.threshold(diff, ESCAPE["diff_thresh"], 255, cv2.THRESH_BINARY)
    k = ESCAPE["open_kernel"]
    if k > 1:
        mask = cv2.morphologyEx(mask, cv2.MORPH_OPEN, np.ones((k, k), np.uint8))
    n, labels, stats, cents = cv2.connectedComponentsWithStats(mask, 8)
    best, best_area = -1, 0
    for i in range(1, n):
        if stats[i, cv2.CC_STAT_AREA] > best_area:
            best, best_area = i, int(stats[i, cv2.CC_STAT_AREA])
    if best < 0 or best_area < ESCAPE["min_blob_area"]:
        return None, None
    blob = np.uint8(labels == best) * 255

    # Fill interior holes (classic flood-from-border). Moving background objects
    # can punch holes in the diff mask; Hu moments must describe the outer
    # silhouette, not the holes. Firmware recognize.cpp mirrors this with a
    # border-BFS on the inverse mask.
    h, w = blob.shape
    ff = blob.copy()
    ffmask = np.zeros((h + 2, w + 2), np.uint8)
    cv2.floodFill(ff, ffmask, (0, 0), 255)
    blob = blob | cv2.bitwise_not(ff)

    # hue histogram over saturated/bright blob pixels (OpenCV hue 0-179)
    hsv = cv2.cvtColor(cv2.resize(frame_bgr, (160, 120)), cv2.COLOR_BGR2HSV)
    sel = (blob > 0) & (hsv[:, :, 1] >= ESCAPE["sat_min"]) & (hsv[:, :, 2] >= ESCAPE["val_min"])
    hues = hsv[:, :, 0][sel]
    hist = np.zeros(ESCAPE["hist_bins"], np.float64)
    if hues.size >= 20:
        hist = np.bincount(np.minimum(hues // 10, ESCAPE["hist_bins"] - 1),
                           minlength=ESCAPE["hist_bins"]).astype(np.float64)
        hist /= hist.sum()
    dom_hue = int(np.argmax(hist) * 10 + 5) if hist.sum() > 0 else -1

    # Hu moments of the blob shape
    m = cv2.moments(blob, binaryImage=True)
    hu = cv2.HuMoments(m).flatten().tolist()
    x, y, w, h = (int(v) for v in stats[best][:4])
    aspect = w / float(h)
    extent = best_area / float(w * h)

    return {"hist": hist.tolist(), "hu": hu, "aspect": aspect,
            "extent": extent, "area": best_area, "hue": dom_hue}, blob


def esc_hu_vec(hu):
    """Log transform, same formula as firmware huVec()."""
    out = []
    for h in hu:
        out.append(math.copysign(math.log10(abs(h)), h) if h != 0 else 0.0)
    return out


def esc_hist_corr(a, b):
    """Pearson correlation, identical to cv2.compareHist(HISTCMP_CORREL)."""
    a, b = np.asarray(a, np.float64), np.asarray(b, np.float64)
    a, b = a - a.mean(), b - b.mean()
    denom = math.sqrt(float((a * a).sum() * (b * b).sum()))
    return float((a * b).sum() / denom) if denom > 0 else 0.0


def esc_score(sig_a, sig_b):
    """Combined color+shape distance → confidence 0..1 (higher = more alike).

    Shape terms: first-two log-Hu moments (high-order ones are noise-fragile),
    extent, and relative area — all robust after the 5x5 morphological open.
    Mirrors firmware escScore() in recognize.cpp.
    """
    hist_dist = 1.0 - esc_hist_corr(sig_a["hist"], sig_b["hist"])
    va, vb = esc_hu_vec(sig_a["hu"]), esc_hu_vec(sig_b["hu"])
    hu2_dist = sum(abs(x - y) for x, y in zip(va[:2], vb[:2])) / 2.0
    ext_dist = abs(sig_a["extent"] - sig_b["extent"])
    area_dist = abs(sig_a["area"] - sig_b["area"]) / max(sig_a["area"], sig_b["area"], 1)
    score = ESCAPE["hist_weight"] * hist_dist + \
        ESCAPE["hu2_weight"] * min(hu2_dist / 1.5, 1.0) + \
        ESCAPE["ext_weight"] * min(ext_dist / 0.15, 1.0) + \
        ESCAPE["area_weight"] * min(area_dist / 0.3, 1.0)
    return max(0.0, 1.0 - score)


def esc_identify(sig, objects):
    """Nearest enrolled object. Returns (obj|None, confidence)."""
    best, best_conf = None, 0.0
    for obj in objects:
        conf = esc_score(sig, obj)
        if conf > best_conf:
            best, best_conf = obj, conf
    if best is None or best_conf < ESCAPE["match_min_conf"]:
        return None, best_conf
    return best, best_conf


def esc_judge_color(sig):
    """Dominant-hue → color name (mirrors firmware escJudgeColor())."""
    if sig is None or sig["hue"] < 0:
        return "unknown"
    h = sig["hue"]
    for name, ranges in ESC_COLOR_RANGES.items():
        if any(lo <= h <= hi for lo, hi in ranges):
            return name
    return "unknown"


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
        # table corners for the mm map (full-res TL TR BR BL; default = the felt
        # rect). POST /calibrate/corners updates them (160x120 coords, x4 here).
        self.table_corners = [(40, 40), (600, 40), (600, 440), (40, 440)]

        self.place = {"active": False, "target": None, "target_gray": None, "diff": 0.0, "locked": False}
        self.events = []               # simulated remote keypresses etc.

        # escape mode state (mirrors firmware escape.cpp)
        self.escape = {
            "baseline": None,           # 160x120 empty-scene reference (color, esc_small)
            "objects": [],              # enrolled: {id,name,hist,hu,aspect,extent,area,hue}
            "next_id": 1,
            "verify": None,             # {"judge","target","deadline","status","label","confidence"}
            "ring": {"pattern": "off", "rgb": [0, 0, 0]},
        }
        self.load_escape_db()

        # AI recognition box state (mirrors firmware ai_recognition.cpp)
        self.ai = {
            "objects": [],              # enrolled: same schema as escape objects
            "next_id": 1,
            "last": None,               # {"label","color","confidence","found"}
        }
        self.load_ai_db()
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
            self.tick_escape()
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
        # ball sidecar (firmware detects on-device; the mock knows ground truth).
        # coords are 160x120 like the box; mm via a linear map inside the corner rect
        corners = self.table_corners   # full-res TL TR BR BL
        (x0, y0) = corners[0]          # TL
        (x1, _)  = corners[1]          # TR
        (_,  y1) = corners[3]          # BL
        wmm, hmm = 1930.0, 1000.0
        balls = []
        if self.synthetic:
            for bx, by, br, bgr in self.scene.balls:
                xmm = (bx - x0) / max(1.0, (x1 - x0)) * wmm
                ymm = (by - y0) / max(1.0, (y1 - y0)) * hmm
                balls.append({"x": round(bx / 4), "y": round(by / 4),
                              "r": round(br / 4), "color": ball_color_name(bgr),
                              "count": 1, "xmm": round(xmm), "ymm": round(ymm)})
        entry = {"file": fname, "epoch": time.time(),
                 "url": f"/shots/{g['id']}/{fname}"}
        sidecar = {"file": fname, "balls": balls}
        with open(os.path.join(gdir, fname.replace(".jpg", ".json")), "w") as f:
            json.dump(sidecar, f)
        with open(os.path.join(LOGS_DIR, f"{g['id']}.jsonl"), "a") as f:
            f.write(json.dumps({"type": "state", **entry, "balls": balls}) + "\n")
        with self.lock:
            self.latest_state_url = entry["url"]
        print(f"[mock] captured {entry['url']} ({len(balls)} balls)")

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

    # ---- escape mode ----
    def load_escape_db(self):
        if not os.path.isfile(ESCAPE_DB_PATH):
            return
        with open(ESCAPE_DB_PATH) as f:
            for line in f:
                try:
                    obj = json.loads(line)
                except json.JSONDecodeError:
                    continue
                self.escape["objects"].append(obj)
                self.escape["next_id"] = max(self.escape["next_id"], obj["id"] + 1)
        if self.escape["objects"]:
            print(f"[mock] escape DB: {len(self.escape['objects'])} objects loaded")

    def save_escape_db(self):
        os.makedirs(ESCAPE_DB_DIR, exist_ok=True)
        with open(ESCAPE_DB_PATH, "w") as f:
            for obj in self.escape["objects"]:
                f.write(json.dumps(obj) + "\n")

    # ---- ai recognition box (mirrors firmware ai_recognition.cpp) ----
    def load_ai_db(self):
        if not os.path.isfile(AI_DB_PATH):
            return
        with open(AI_DB_PATH) as f:
            for line in f:
                try:
                    obj = json.loads(line)
                except json.JSONDecodeError:
                    continue
                self.ai["objects"].append(obj)
                self.ai["next_id"] = max(self.ai["next_id"], obj["id"] + 1)
        if self.ai["objects"]:
            print(f"[mock] ai DB: {len(self.ai['objects'])} objects loaded")

    def save_ai_db(self):
        os.makedirs(AI_DB_DIR, exist_ok=True)
        with open(AI_DB_PATH, "w") as f:
            for obj in self.ai["objects"]:
                f.write(json.dumps(obj) + "\n")

    def ai_enroll(self, name):
        base = self.escape_baseline()
        frame = self.escape_frame()
        if base is None or frame is None:
            return None, "no frame"
        sig, _ = esc_extract_signature(frame, base)
        if sig is None:
            return None, "no object in view"
        obj = {"id": self.ai["next_id"], "name": name, **sig}
        with self.lock:
            self.ai["objects"].append(obj)
            self.ai["next_id"] += 1
        self.save_ai_db()
        self.push_event({"type": "ai_enroll", "detail": f"{obj['id']}:{name}"})
        print(f"[mock] ai enrolled #{obj['id']} {name!r} hue={sig['hue']} area={sig['area']}")
        return obj, None

    def ai_recognize(self):
        base = self.escape_baseline()
        frame = self.escape_frame()
        if base is None or frame is None:
            return None
        sig, _ = esc_extract_signature(frame, base)
        best, best_conf = None, 0.0
        color = "unknown"
        if sig is not None:
            color = esc_judge_color(sig)
            for o in self.ai["objects"]:
                c = esc_score(sig, o)
                if c > best_conf:
                    best, best_conf = o, c
        found = best is not None and best_conf >= ESCAPE["match_min_conf"]
        result = {"label": best["name"] if found else "",
                  "color": color if sig is not None else "",
                  "confidence": round(best_conf, 3), "found": found}
        with self.lock:
            self.ai["last"] = result
        self.push_event({"type": "ai_recognize" if found else "ai_unknown",
                         "detail": f"{result['label'] or color} {result['confidence']:.0%}"})
        print(f"[mock] ai recognize: {result}")
        return result

    def escape_baseline(self):
        """160x120 empty-scene reference in color; captured lazily, refreshable."""
        if self.escape["baseline"] is None:
            if self.synthetic:
                frame = self.scene.render_baseline()
            else:
                frame = self.grab_frame()
            if frame is not None:
                self.escape["baseline"] = esc_small(frame)
        return self.escape["baseline"]

    def escape_frame(self):
        """Current frame for judging (webcam: live; synthetic: scripted scene)."""
        return self.grab_frame()

    def tick_escape(self):
        """Runs from the 5 fps loop: drives the pending-verify FSM."""
        with self.lock:
            v = self.escape["verify"]
        if not v or v["status"] != "pending":
            return
        planted = self.synthetic and self.scene.planted is not None
        if planted:
            self.escape_run_judge()
        elif time.time() > v["deadline"]:
            with self.lock:
                v.update({"status": "timeout", "label": "", "confidence": 0})
            self.push_event({"type": "escape_verify", "detail": "timeout"})
            print("[mock] escape verify: TIMEOUT (nothing shown)")

    def escape_run_judge(self):
        base = self.escape_baseline()
        frame = self.escape_frame()
        if base is None or frame is None:
            with self.lock:
                self.escape["verify"].update({"status": "error", "label": "no frame", "confidence": 0})
            return
        sig, _ = esc_extract_signature(frame, base)
        with self.lock:
            v = self.escape["verify"]
            if v is None:
                return
            judge, target = v["judge"], v["target"]
        if judge == ESC_JUDGE_OBJECT:
            obj, conf = esc_identify(sig, self.escape["objects"]) if sig else (None, 0.0)
            label = obj["name"] if obj else ""
            status = "match" if (obj and obj["name"] == target) else "no_match"
        elif judge == ESC_JUDGE_IMAGENET:
            # dev stub: the planted object's declared label is the "imagenet" read
            planted = self.scene.planted if self.synthetic else None
            label = planted.get("label", "") if planted else ""
            conf = 0.75 if label else 0.0
            status = "match" if (label and label == target) else "no_match"
            print("[mock] escape imagenet judge: STUB (planted label)")
        else:  # color
            label = esc_judge_color(sig)
            conf = 0.9 if label != "unknown" else 0.0
            status = "match" if label == target else "no_match"
        if sig is None and judge != ESC_JUDGE_IMAGENET:
            status, label, conf = "no_match", "", 0.0
        with self.lock:
            v.update({"status": status, "label": label, "confidence": round(conf, 3)})
        self.push_event({"type": "escape_verify",
                         "detail": f"{status}:{label or 'nothing'} (want {target})"})
        print(f"[mock] escape verify: {status} label={label!r} want={target!r} conf={conf:.2f}")

    def escape_enroll(self, name):
        base = self.escape_baseline()
        frame = self.escape_frame()
        if base is None or frame is None:
            return None, "no frame"
        sig, _ = esc_extract_signature(frame, base)
        if sig is None:
            return None, "no object in range"
        obj = {"id": self.escape["next_id"], "name": name, **sig}
        with self.lock:
            self.escape["objects"].append(obj)
            self.escape["next_id"] += 1
        self.save_escape_db()
        self.push_event({"type": "escape_enroll", "detail": f"{obj['id']}:{name}"})
        print(f"[mock] escape enrolled #{obj['id']} {name!r} hue={sig['hue']} area={sig['area']}")
        return obj, None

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
        planted = self.synthetic and self.scene.planted is not None
        if planted:
            dist = 300  # fake held-up object inside the 200-400 mm ToF trigger
        else:
            dist = 400 if obstructed else self.table_dist_mm + random.randint(-4, 4)
        pitch = -89.5 + random.uniform(-0.4, 0.4)
        roll = random.uniform(-0.4, 0.4)
        flat_ok = abs(pitch + 90) < 10 and abs(roll) < 10
        with self.lock:
            esc_verify = dict(self.escape["verify"]) if self.escape["verify"] else None
            esc_ring = dict(self.escape["ring"])
            esc_objects = [{"id": o["id"], "name": o["name"], "hue": o["hue"], "area": o["area"]}
                           for o in self.escape["objects"]]
            ai_last = dict(self.ai["last"]) if self.ai["last"] else None
            ai_count = len(self.ai["objects"])
        tel = {
            "fw": "stage3-mock",
            "mode": MOCK_MODE,  # --mode flag; the mock serves all endpoints regardless
            "fsm": fsm,
            "states_captured": counter,
            "latest_state": self.latest_state_url,
            "imu": {"pitch_deg": round(pitch, 1), "roll_deg": round(roll, 1), "flat_ok": flat_ok},
            "tof": {"dist_mm": dist, "table_dist_mm": self.table_dist_mm,
                    "clear_ok": not obstructed},
            "mount_ok": flat_ok and 300 <= self.table_dist_mm <= 2500,
            "battery": {"pct": round(self.battery_pct, 1), "v_mv": int(3300 + self.battery_pct * 9)},
            "place": place,
            "escape": {"verify": esc_verify, "ring": esc_ring, "objects": esc_objects},
            "ai": {"objects": ai_count,
                   "label": (ai_last or {}).get("label", ""),
                   "color": (ai_last or {}).get("color", ""),
                   "confidence": (ai_last or {}).get("confidence", 0),
                   "found": (ai_last or {}).get("found", False),
                   "busy": False},
            "game": None,
        }
        if g:
            tel["game"] = {"active": True, "id": g["id"], "p1": g["p1"], "p2": g["p2"],
                           "started_epoch": g["started"],
                           "elapsed_s": int(time.time() - g["started"])}
        return tel


BOX = None  # set in main()
MOCK_MODE = "billiards"  # set in main() via --mode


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
            url = BOX.latest_state_url
            if q.get("json", [""])[0] == "1":   # ball-position sidecar
                url = url.replace(".jpg", ".json")
            return self._serve_shot(url)
        if path == "/history":
            game = q.get("game", [None])[0]
            return self._history(game)
        if path == "/events":
            with BOX.lock:
                ev, BOX.events = BOX.events, []
            return self._json({"events": ev})
        if path == "/escape/objects":
            with BOX.lock:
                objs = [{"id": o["id"], "name": o["name"], "hue": o["hue"], "area": o["area"]}
                        for o in BOX.escape["objects"]]
            return self._json({"objects": objs})
        if path == "/escape/verify":
            with BOX.lock:
                v = dict(BOX.escape["verify"]) if BOX.escape["verify"] else None
            if not v:
                return self._json({"status": "none"})
            return self._json({k: v.get(k) for k in
                               ("status", "label", "confidence", "judge", "target")})
        if path == "/ai/objects":
            with BOX.lock:
                objs = [{"id": o["id"], "name": o["name"], "hue": o["hue"], "area": o["area"]}
                        for o in BOX.ai["objects"]]
            return self._json({"objects": objs})
        if path == "/ai/recognize":
            with BOX.lock:
                last = dict(BOX.ai["last"]) if BOX.ai["last"] else None
            if not last:
                return self._json({"status": "done", "label": "", "color": "",
                                   "confidence": 0, "found": False})
            return self._json({"status": "done", **last})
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
        ctype = "application/json" if safe.endswith(".json") else "image/jpeg"
        self._serve_file(safe, ctype)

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

        # ── escape mode (mirrors firmware http_api.cpp /escape/* endpoints) ──
        if u.path == "/escape/enroll":
            name = str(body.get("name", "")).strip()
            if not name:
                return self._json({"ok": False, "error": "name required"}, 400)
            if len(BOX.escape["objects"]) >= 24:
                return self._json({"ok": False, "status": "full",
                                   "error": "object DB full (24)"}, 400)
            obj, err = BOX.escape_enroll(name[:23])
            if obj is None:
                return self._json({"ok": False, "status": "no_object", "error": err}, 400)
            return self._json({"ok": True, "status": "ok", "id": obj["id"],
                               "name": obj["name"], "hue": obj["hue"], "area": obj["area"]})

        if u.path == "/escape/verify":
            judge = body.get("judge", ESC_JUDGE_COLOR)
            if judge not in (ESC_JUDGE_COLOR, ESC_JUDGE_OBJECT, ESC_JUDGE_IMAGENET):
                return self._json({"ok": False, "error": "bad judge type"}, 400)
            target = str(body.get("target", ""))[:23]
            timeout_ms = int(body.get("timeout_ms", 30000))
            with BOX.lock:
                if BOX.escape["verify"] and BOX.escape["verify"]["status"] == "pending":
                    return self._json({"ok": False, "status": "busy"}, 409)
                BOX.escape["verify"] = {
                    "judge": judge, "target": target,
                    "deadline": time.time() + timeout_ms / 1000.0,
                    "status": "pending", "label": "", "confidence": 0,
                }
            print(f"[mock] escape verify started: {judge}={target!r}")
            return self._json({"ok": True, "status": "pending"})

        if u.path == "/escape/ring":
            pattern = str(body.get("pattern", "off"))
            rgb = body.get("rgb", [0, 0, 0])
            with BOX.lock:
                BOX.escape["ring"] = {"pattern": pattern, "rgb": [int(c) for c in rgb[:3]]}
            BOX.push_event({"type": "escape_ring", "detail": f"{pattern} {rgb}"})
            print(f"[mock] escape ring: {pattern} {rgb}")
            return self._json({"ok": True})

        if u.path == "/escape/baseline":
            with BOX.lock:
                BOX.escape["baseline"] = None
            ok = BOX.escape_baseline() is not None
            print(f"[mock] escape baseline recaptured: {ok}")
            return self._json({"ok": ok})

        # ── ai recognition box (mirrors firmware http_api.cpp /ai/* endpoints) ──
        if u.path == "/ai/enroll":
            name = str(body.get("name", "")).strip()
            if not name:
                return self._json({"ok": False, "error": "name required"}, 400)
            if len(BOX.ai["objects"]) >= 24:
                return self._json({"ok": False, "status": "full",
                                   "error": "object DB full (24)"}, 400)
            obj, err = BOX.ai_enroll(name[:23])
            if obj is None:
                return self._json({"ok": False, "status": "no_object", "error": err}, 400)
            return self._json({"ok": True, "status": "ok", "id": obj["id"],
                               "name": obj["name"], "hue": obj["hue"], "area": obj["area"]})

        if u.path == "/ai/recognize":
            result = BOX.ai_recognize()
            if result is None:
                return self._json({"ok": False, "error": "no frame"}, 400)
            return self._json({"ok": True, **result})

        if u.path == "/ai/baseline":
            with BOX.lock:
                BOX.escape["baseline"] = None   # shared scene baseline (mock)
            ok = BOX.escape_baseline() is not None
            print(f"[mock] ai baseline recaptured: {ok}")
            return self._json({"ok": ok})

        if u.path == "/escape/plant_object":  # dev helper: hold an object up
            bgr = body.get("bgr", [200, 200, 200])
            shape = str(body.get("shape", "circle"))
            label = str(body.get("label", ""))
            if not BOX.synthetic:
                print("[mock] plant_object: webcam mode — point a real object at the lens")
                return self._json({"ok": True, "note": "webcam mode, judging real frame"})
            with BOX.lock:
                BOX.scene.planted = {"bgr": [int(c) for c in bgr[:3]],
                                     "shape": shape, "label": label}
                BOX.scene.hand_until = 0  # clear any active hand blob
            print(f"[mock] planted object: {shape} bgr={bgr} label={label!r}")
            return self._json({"ok": True})

        if u.path == "/escape/remove_object":
            if BOX.synthetic:
                with BOX.lock:
                    BOX.scene.planted = None
            print("[mock] planted object removed")
            return self._json({"ok": True})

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

        if u.path == "/calibrate/corners":
            corners = body.get("corners")
            if not isinstance(corners, list) or len(corners) != 8:
                return self._json({"ok": False, "error": "need exactly 8 numbers (4 corners x,y)"}, 400)
            pts = [(float(corners[i]), float(corners[i + 1])) for i in range(0, 8, 2)]
            with BOX.lock:
                BOX.table_corners = [(x * 4, y * 4) for x, y in pts]  # 160x120 → full-res
            print(f"[mock] table corners set: {pts}")
            return self._json({"ok": True, "step": 4, "homography": True})

        return self._send(404, b"unknown endpoint")

    # -- DELETE --
    def do_DELETE(self):
        u = urlparse(self.path)
        if u.path.startswith("/ai/objects/"):
            try:
                oid = int(u.path.rsplit("/", 1)[1])
            except ValueError:
                return self._json({"ok": False, "error": "bad id"}, 400)
            with BOX.lock:
                before = len(BOX.ai["objects"])
                BOX.ai["objects"] = [o for o in BOX.ai["objects"] if o["id"] != oid]
                removed = len(BOX.ai["objects"]) < before
            if removed:
                BOX.save_ai_db()
                print(f"[mock] ai object #{oid} deleted")
                return self._json({"ok": True})
            return self._json({"ok": False, "error": "not found"}, 404)
        if u.path.startswith("/escape/objects/"):
            try:
                oid = int(u.path.rsplit("/", 1)[1])
            except ValueError:
                return self._json({"ok": False, "error": "bad id"}, 400)
            with BOX.lock:
                before = len(BOX.escape["objects"])
                BOX.escape["objects"] = [o for o in BOX.escape["objects"] if o["id"] != oid]
                removed = len(BOX.escape["objects"]) < before
            if removed:
                BOX.save_escape_db()
                print(f"[mock] escape object #{oid} deleted")
                return self._json({"ok": True})
            return self._json({"ok": False, "error": "not found"}, 404)
        return self._send(404, b"unknown endpoint")


def main():
    global BOX, MOCK_MODE
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--synthetic", action="store_true",
                    help="use a generated pool-table scene instead of the webcam")
    ap.add_argument("--mode", default="billiards",
                    choices=["billiards", "companion", "aibox"],
                    help="value reported as telemetry mode (lets the web app show "
                         "its mode-specific UI; all endpoints stay enabled, the "
                         "mock always serves everything)")
    args = ap.parse_args()
    MOCK_MODE = args.mode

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
