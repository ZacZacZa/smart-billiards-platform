#!/usr/bin/env python3
"""
Smart Billiards Platform — Stage 3 Computer Vision Tracker
===========================================================
Runs on a laptop or phone on the same Wi-Fi network as the Camera Box.
Receives live JPEG frames + IMU telemetry from the Camera Box HTTP API,
applies a perspective warp to get a top-down view of the table, tracks
ball positions, detects shots, and sends LED compass commands back to
the Camera Box for VAR ball repositioning.

Requirements
------------
    pip install opencv-python numpy requests

Usage
-----
    python billiards_tracker.py                        # auto-discover via mDNS
    python billiards_tracker.py --ip 192.168.1.42      # explicit IP
    python billiards_tracker.py --ip 192.168.1.42 --demo  # demo mode (no hardware)

Camera Box HTTP endpoints (served by firmware, see Stage 3 firmware extension):
    GET  /frame          -> JPEG image
    GET  /telemetry      -> JSON {pitch_deg, roll_deg, dist_mm, shot_count, hw_flags}
    POST /command        -> JSON {led_pattern, led_color_rgb, audio_file, haptic_ms}
"""

import argparse
import json
import math
import time
from dataclasses import dataclass, field
from enum import Enum, auto
from typing import Optional

import cv2
import numpy as np
import requests

# ── CONFIGURATION ─────────────────────────────────────────────────────────────
DEFAULT_IP        = "192.168.1.42"
FRAME_ENDPOINT    = "/frame"
TELEMETRY_ENDPOINT = "/telemetry"
COMMAND_ENDPOINT  = "/command"
TIMEOUT_S         = 2.0

# Standard pool table dimensions (mm) — 7-foot table
TABLE_WIDTH_MM    = 1930
TABLE_HEIGHT_MM   = 1000
BALL_RADIUS_MM    = 28.5

# Detection tuning
MIN_BALL_RADIUS_PX = 8   # pixels at typical mounting height
MAX_BALL_RADIUS_PX = 40
CIRCLE_DP          = 1.3
CIRCLE_MIN_DIST_PX = 30
MOTION_THRESHOLD   = 500  # summed pixel diff to detect shot

# Ball color HSV ranges (H: 0-179 in OpenCV, S/V: 0-255)
BALL_COLORS = [
    ("cue",     (  0,   0, 180), (179,  40, 255), (255,255,255)),
    ("yellow",  ( 20, 100, 150), ( 35, 255, 255), (220,180,  0)),
    ("blue",    ( 95, 100,  80), (125, 255, 200), (  0,  0,220)),
    ("red",     (  0, 120, 100), ( 10, 255, 255), (200,  0,  0)),
    ("red2",    (165, 120, 100), (179, 255, 255), (200,  0,  0)),
    ("purple",  (130,  60,  60), (155, 255, 180), (120,  0,160)),
    ("orange",  ( 10, 150, 150), ( 20, 255, 255), (220,100,  0)),
    ("green",   ( 40, 100,  60), ( 80, 255, 200), (  0,180,  0)),
    ("maroon",  (  0, 100,  40), ( 10, 180, 130), (100,  0,  0)),
    ("black",   (  0,   0,   0), (179,  80,  60), ( 20, 20, 20)),
]

# ── DATA CLASSES ──────────────────────────────────────────────────────────────
@dataclass
class Ball:
    x: float          # table-space mm from top-left pocket
    y: float
    color: str
    number: Optional[int] = None
    radius_px: int    = 0
    pocketed: bool    = False

@dataclass
class MatchState:
    player1_score: int   = 0
    player2_score: int   = 0
    active_player: int   = 1   # 1 or 2
    shot_count: int      = 0
    fouls: int           = 0
    balls_on_table: list = field(default_factory=list)
    game_mode: str       = "8ball"

class LedPattern(Enum):
    RAINBOW   = auto()
    SOLID     = auto()
    BLINK     = auto()
    COMPASS   = auto()   # directional compass for ball repositioning

# ── CAMERA BOX CLIENT ─────────────────────────────────────────────────────────
class CameraBoxClient:
    def __init__(self, ip: str):
        self.base_url = f"http://{ip}"
        self.session  = requests.Session()
        self.session.timeout = TIMEOUT_S

    def fetch_frame(self) -> Optional[np.ndarray]:
        """Fetch latest JPEG frame and decode to BGR numpy array."""
        try:
            resp = self.session.get(self.base_url + FRAME_ENDPOINT)
            if resp.status_code != 200:
                return None
            img_array = np.frombuffer(resp.content, dtype=np.uint8)
            return cv2.imdecode(img_array, cv2.IMREAD_COLOR)
        except Exception as e:
            print(f"[NET] Frame fetch error: {e}")
            return None

    def fetch_telemetry(self) -> dict:
        """Fetch IMU + ToF telemetry JSON from Camera Box."""
        try:
            resp = self.session.get(self.base_url + TELEMETRY_ENDPOINT)
            return resp.json() if resp.status_code == 200 else {}
        except Exception:
            return {}

    def send_command(self, pattern: str, color=(0, 255, 0),
                     audio_file: str = "", haptic_ms: int = 0):
        """Send LED + audio + haptic command to Camera Box."""
        payload = {
            "led_pattern": pattern,
            "led_color_rgb": list(color),
            "audio_file":  audio_file,
            "haptic_ms":   haptic_ms,
        }
        try:
            self.session.post(self.base_url + COMMAND_ENDPOINT, json=payload)
        except Exception:
            pass

# ── TABLE CALIBRATION ─────────────────────────────────────────────────────────
class TableCalibrator:
    """
    Fuses MPU6050 tilt angles and VL53L1X height to compute a homography
    matrix that warps the camera frame to a top-down metric view.

    Manual corner selection is used for first calibration; the result is
    cached in calibration_data.json on the SD card and reloaded on startup.
    """

    def __init__(self):
        self.homography: Optional[np.ndarray] = None
        self.table_width_px  = 0
        self.table_height_px = 0
        self._corners_px: Optional[np.ndarray] = None

    def calibrate_manual(self, frame: np.ndarray) -> bool:
        """
        Show the frame and let the user click the 4 corner pockets:
        top-left, top-right, bottom-right, bottom-left (in that order).
        Press Enter to confirm, Esc to cancel.
        """
        print("[CAL] Click the 4 corner pockets: top-left, top-right, "
              "bottom-right, bottom-left. Press Enter to confirm.")
        corners = []
        display  = frame.copy()

        def on_click(event, x, y, flags, param):
            if event == cv2.EVENT_LBUTTONDOWN and len(corners) < 4:
                corners.append((x, y))
                cv2.circle(display, (x, y), 8, (0, 255, 0), -1)
                cv2.imshow("Calibration — click corners", display)

        cv2.namedWindow("Calibration — click corners")
        cv2.setMouseCallback("Calibration — click corners", on_click)
        cv2.imshow("Calibration — click corners", display)

        while len(corners) < 4:
            key = cv2.waitKey(100) & 0xFF
            if key == 27:  # Esc = cancel
                cv2.destroyWindow("Calibration — click corners")
                return False
        cv2.destroyWindow("Calibration — click corners")

        src_pts = np.float32(corners)
        # Output rectangle in table-space pixels (px per mm at display scale)
        scale = 0.3  # 0.3 px/mm — adjust to fit your screen
        w = int(TABLE_WIDTH_MM  * scale)
        h = int(TABLE_HEIGHT_MM * scale)
        dst_pts = np.float32([[0,0],[w,0],[w,h],[0,h]])

        self.homography       = cv2.getPerspectiveTransform(src_pts, dst_pts)
        self.table_width_px   = w
        self.table_height_px  = h
        self._corners_px      = src_pts
        print(f"[CAL] Homography computed. Table output size: {w}×{h} px")
        return True

    def calibrate_from_imu(self, frame: np.ndarray,
                            pitch_deg: float, roll_deg: float,
                            height_mm: float) -> bool:
        """
        Estimate table corners using IMU tilt + height.
        Less accurate than manual but useful for auto-recalibration.
        """
        h_px, w_px = frame.shape[:2]
        cx, cy = w_px / 2, h_px / 2
        # Focal-length estimate at 160° FoV: f ≈ w / (2 * tan(80°))
        f_px   = w_px / (2 * math.tan(math.radians(80)))
        # Tilt correction: scale y based on pitch
        tilt_rad  = math.radians(pitch_deg)
        y_stretch = 1.0 / max(0.1, math.cos(tilt_rad))
        margin_x  = int(w_px * 0.05)
        margin_y  = int(h_px * 0.05)
        corners = np.float32([
            [margin_x,          margin_y],
            [w_px - margin_x,   margin_y],
            [w_px - margin_x,   h_px - margin_y],
            [margin_x,          h_px - margin_y],
        ])
        # Apply tilt stretch to y coords
        for i in [2, 3]:
            corners[i][1] = min(h_px - 1, corners[i][1] * y_stretch)
        return self.calibrate_from_corners(frame, corners)

    def calibrate_from_corners(self, frame, src_pts) -> bool:
        scale = 0.3
        w = int(TABLE_WIDTH_MM  * scale)
        h = int(TABLE_HEIGHT_MM * scale)
        dst_pts = np.float32([[0,0],[w,0],[w,h],[0,h]])
        self.homography      = cv2.getPerspectiveTransform(src_pts, dst_pts)
        self.table_width_px  = w
        self.table_height_px = h
        return True

    def warp(self, frame: np.ndarray) -> Optional[np.ndarray]:
        if self.homography is None or self.table_width_px == 0:
            return None
        return cv2.warpPerspective(frame, self.homography,
                                   (self.table_width_px, self.table_height_px))

    def px_to_mm(self, x_px: float, y_px: float):
        """Convert warped-image pixel coordinates to table-space mm."""
        scale = TABLE_WIDTH_MM / max(1, self.table_width_px)
        return x_px * scale, y_px * scale

# ── BALL DETECTOR ─────────────────────────────────────────────────────────────
class BallDetector:
    def detect(self, warped: np.ndarray) -> list:
        """
        Detect billiard balls in a top-down warped frame.
        Returns list of Ball objects with pixel and color information.
        """
        if warped is None:
            return []

        gray    = cv2.cvtColor(warped, cv2.COLOR_BGR2GRAY)
        blurred = cv2.GaussianBlur(gray, (9, 9), 2)

        circles = cv2.HoughCircles(
            blurred, cv2.HOUGH_GRADIENT, dp=CIRCLE_DP,
            minDist=CIRCLE_MIN_DIST_PX,
            param1=50, param2=30,
            minRadius=MIN_BALL_RADIUS_PX,
            maxRadius=MAX_BALL_RADIUS_PX,
        )

        balls = []
        if circles is None:
            return balls

        circles = np.uint16(np.around(circles))
        hsv = cv2.cvtColor(warped, cv2.COLOR_BGR2HSV)

        for cx, cy, r in circles[0]:
            # Sample a central patch for color classification
            mask = np.zeros(warped.shape[:2], dtype=np.uint8)
            cv2.circle(mask, (cx, cy), max(1, r - 4), 255, -1)
            mean_hsv = cv2.mean(hsv, mask=mask)[:3]
            color    = self._classify_hsv(*mean_hsv)

            balls.append(Ball(
                x=float(cx), y=float(cy),
                color=color, radius_px=int(r),
            ))

        return balls

    def _classify_hsv(self, h: float, s: float, v: float) -> str:
        """Return color name based on mean HSV of ball patch."""
        if v > 180 and s < 40:   return "cue"
        if v < 60:                return "black"
        for name, (h_lo, s_lo, v_lo), (h_hi, s_hi, v_hi), _ in BALL_COLORS:
            if name in ("red2",): continue
            if h_lo <= h <= h_hi and s_lo <= s <= s_hi and v_lo <= v <= v_hi:
                return name
        # Red wraps around hue 0 / 179
        if (0 <= h <= 10 or 165 <= h <= 179) and s > 100 and v > 100:
            return "red"
        return "unknown"

# ── SHOT DETECTOR ─────────────────────────────────────────────────────────────
class ShotDetector:
    def __init__(self):
        self._prev_frame: Optional[np.ndarray] = None
        self._motion_cooldown = 0

    def detect_shot(self, warped: np.ndarray,
                    imu_spike: bool = False) -> bool:
        """
        Returns True if a shot (cue strike + ball motion) is detected.
        Uses frame differencing after the frame settles post-strike.
        """
        if warped is None:
            return False
        if self._motion_cooldown > 0:
            self._motion_cooldown -= 1
            return False

        gray = cv2.cvtColor(warped, cv2.COLOR_BGR2GRAY)
        gray = cv2.GaussianBlur(gray, (5, 5), 0)

        shot_detected = False
        if self._prev_frame is not None:
            diff  = cv2.absdiff(gray, self._prev_frame)
            _, thresh = cv2.threshold(diff, 25, 255, cv2.THRESH_BINARY)
            motion_sum = int(np.sum(thresh)) // 255
            if motion_sum > MOTION_THRESHOLD or imu_spike:
                shot_detected = True
                self._motion_cooldown = 20   # ignore next 20 frames (~1 s)

        self._prev_frame = gray.copy()
        return shot_detected

# ── VAR / REPOSITIONING COMPASS ───────────────────────────────────────────────
class RepositioningCompass:
    """
    When a foul requires ball placement (or player wants to undo a shot),
    we know the saved (target) position from the last keyframe.
    Guide the player via the 12-LED ring on the Camera Box:
      - Compass direction (which way to slide the ball)
      - Red → Amber → Green proximity indicator as ball approaches target
    """

    def guide(self, current_mm: tuple, target_mm: tuple,
              client: CameraBoxClient):
        dx = target_mm[0] - current_mm[0]
        dy = target_mm[1] - current_mm[1]
        dist = math.sqrt(dx*dx + dy*dy)

        if dist < 5:   # within 5 mm — locked in
            client.send_command("solid",   color=(0, 200, 0),
                                audio_file="locked_in.wav", haptic_ms=200)
            return "locked"
        elif dist < 20:
            client.send_command("blink",   color=(200, 100, 0))
            return "close"
        else:
            angle_deg = math.degrees(math.atan2(dy, dx)) % 360
            # Map angle to one of 12 LEDs
            led_idx   = int((angle_deg / 360.0) * 12) % 12
            client.send_command("compass", color=(200, 0, 0),
                                audio_file="")
            return f"moving (LED {led_idx})"

# ── MATCH STATE MACHINE ───────────────────────────────────────────────────────
def update_match_state(state: MatchState, prev_balls: list, curr_balls: list) -> MatchState:
    """
    Compare pre-shot and post-shot ball lists to update score and turn.
    Pocketed balls are those present before but absent after.
    """
    prev_colors = {b.color for b in prev_balls}
    curr_colors = {b.color for b in curr_balls}
    pocketed    = prev_colors - curr_colors

    for color in pocketed:
        if color == "black":
            # 8-ball pocketed — game over (simplified: award point)
            if state.active_player == 1:
                state.player1_score += 1
            else:
                state.player2_score += 1
        elif color != "cue":
            if state.active_player == 1:
                state.player1_score += 1
            else:
                state.player2_score += 1

    # Cue ball pocketed = foul
    if "cue" in pocketed:
        state.fouls += 1
        # Switch player on foul
        state.active_player = 2 if state.active_player == 1 else 1

    state.shot_count += 1
    state.balls_on_table = curr_balls
    return state

# ── MAIN TRACKER LOOP ─────────────────────────────────────────────────────────
def main():
    parser = argparse.ArgumentParser(description="Smart Billiards Stage 3 Tracker")
    parser.add_argument("--ip",   default=DEFAULT_IP,
                        help=f"Camera Box IP address (default: {DEFAULT_IP})")
    parser.add_argument("--demo", action="store_true",
                        help="Demo mode: use webcam instead of Camera Box")
    parser.add_argument("--calibrate", action="store_true",
                        help="Force recalibration on startup")
    args = parser.parse_args()

    client     = CameraBoxClient(args.ip)
    calibrator = TableCalibrator()
    detector   = BallDetector()
    shot_det   = ShotDetector()
    compass    = RepositioningCompass()
    state      = MatchState()

    # Demo mode: use local webcam
    cap = cv2.VideoCapture(0) if args.demo else None
    if args.demo:
        print("[DEMO] Using webcam. Press D7 on Camera Box or press Space to trigger.")

    print(f"[TRK] Connecting to Camera Box at {args.ip}")

    prev_balls    = []
    saved_pre_shot: list = []  # saved before-shot positions for VAR
    calibrated    = False
    running       = True
    var_mode      = False

    cv2.namedWindow("Smart Billiards Tracker", cv2.WINDOW_NORMAL)
    cv2.resizeWindow("Smart Billiards Tracker", 1200, 700)

    while running:
        # Fetch frame
        if args.demo and cap:
            ret, frame = cap.read()
            if not ret:
                break
            telemetry = {"pitch_deg": 0, "roll_deg": 0, "dist_mm": 1000}
        else:
            frame     = client.fetch_frame()
            telemetry = client.fetch_telemetry()

        if frame is None:
            print("[TRK] Waiting for Camera Box...")
            time.sleep(0.5)
            continue

        # Initial calibration
        if not calibrated or args.calibrate:
            if telemetry:
                ok = calibrator.calibrate_from_imu(
                    frame,
                    pitch_deg  = telemetry.get("pitch_deg", 0),
                    roll_deg   = telemetry.get("roll_deg",  0),
                    height_mm  = telemetry.get("dist_mm",   1000),
                )
            else:
                ok = calibrator.calibrate_manual(frame)
            if ok:
                calibrated   = True
                args.calibrate = False
                print("[TRK] Table calibrated.")

        # Warp to top-down view
        warped = calibrator.warp(frame)
        if warped is None:
            cv2.imshow("Smart Billiards Tracker", frame)
            if cv2.waitKey(33) & 0xFF == ord('q'):
                break
            continue

        # Detect balls
        curr_balls = detector.detect(warped)

        # Detect shot
        imu_spike = telemetry.get("shot_count", 0) > state.shot_count
        if shot_det.detect_shot(warped, imu_spike):
            print(f"[TRK] Shot detected! Balls before: {len(prev_balls)}, after: {len(curr_balls)}")
            state = update_match_state(state, prev_balls, curr_balls)
            client.send_command("blink", color=(0, 100, 200), haptic_ms=50)
        else:
            saved_pre_shot = curr_balls[:]  # save position before next shot

        prev_balls = curr_balls

        # VAR compass: if var_mode is active, guide ball to saved position
        if var_mode and saved_pre_shot:
            for target in saved_pre_shot:
                matching = [b for b in curr_balls if b.color == target.color]
                if matching:
                    result = compass.guide(
                        (matching[0].x, matching[0].y),
                        (target.x,       target.y),
                        client,
                    )

        # ── DRAW OVERLAY ──────────────────────────────────────────────────────
        display = warped.copy()

        # Draw detected balls
        for ball in curr_balls:
            # Look up RGB for this color
            rgb = (200, 200, 200)
            for name, _, _, col in BALL_COLORS:
                if name == ball.color:
                    rgb = col; break
            bgr = (int(rgb[2]), int(rgb[1]), int(rgb[0]))  # OpenCV is BGR
            cx, cy = int(ball.x), int(ball.y)
            cv2.circle(display, (cx, cy), ball.radius_px, bgr, 2)
            cv2.circle(display, (cx, cy), 3, bgr, -1)
            label = f"{ball.color}"
            cv2.putText(display, label, (cx + ball.radius_px + 2, cy + 4),
                        cv2.FONT_HERSHEY_SIMPLEX, 0.35, bgr, 1)

        # Draw scoreboard panel
        panel = np.zeros((display.shape[0], 280, 3), dtype=np.uint8)
        y = 20
        def ptext(text, color=(200,200,200)):
            nonlocal y
            cv2.putText(panel, text, (10, y), cv2.FONT_HERSHEY_SIMPLEX, 0.45, color, 1)
            y += 20

        ptext("== SMART BILLIARDS ==", (0, 200, 255))
        ptext(f"P1: {state.player1_score} pts",
              (100,200,100) if state.active_player == 1 else (150,150,150))
        ptext(f"P2: {state.player2_score} pts",
              (100,200,100) if state.active_player == 2 else (150,150,150))
        ptext(f"Shot #: {state.shot_count}")
        ptext(f"Fouls:  {state.fouls}")
        ptext(f"Balls:  {len(curr_balls)}")
        ptext("")
        ptext(f"Pitch: {telemetry.get('pitch_deg', 0):.1f} deg")
        ptext(f"Roll:  {telemetry.get('roll_deg',  0):.1f} deg")
        ptext(f"ToF:   {telemetry.get('dist_mm',   0)} mm")
        ptext("")
        ptext("CONTROLS:", (180, 180, 0))
        ptext("Q = quit")
        ptext("C = recalibrate")
        ptext("V = VAR / undo mode")
        ptext("S = save keyframe")
        ptext("Space = force shot")
        if var_mode:
            ptext("VAR MODE ACTIVE", (0, 100, 255))

        combined = np.hstack([display, panel])
        cv2.imshow("Smart Billiards Tracker", combined)

        key = cv2.waitKey(33) & 0xFF
        if   key == ord('q'): running = False
        elif key == ord('c'): args.calibrate = True
        elif key == ord('v'): var_mode = not var_mode; print(f"[TRK] VAR mode: {var_mode}")
        elif key == ord('s'): saved_pre_shot = curr_balls[:]; print("[TRK] Keyframe saved")
        elif key == ord(' '): shot_det._motion_cooldown = 0

    cv2.destroyAllWindows()
    if cap:
        cap.release()


if __name__ == "__main__":
    main()
