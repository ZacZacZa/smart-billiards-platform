#!/usr/bin/env python3
"""Generate demo assets for the Neocities copy of the web app:
   - demo/frames/*.jpg     (cycled as a fake live stream in demo mode)
   - demo/states/*.jpg     (sample settled states for History/Place)
   - demo/manifest.json
   - ../icon-192.png, ../icon-512.png  (PWA icons, 8-ball design)

Run with the repo venv:  ../../.venv/bin/python generate_demo.py
"""
import json
import os
import sys
import time

import cv2
import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "vision"))
from mock_camera_box import SyntheticScene  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))


def save(img, name):
    path = os.path.join(HERE, name)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    cv2.imwrite(path, img, [cv2.IMWRITE_JPEG_QUALITY, 88])
    print("wrote", name)


def make_icon(size):
    img = np.zeros((size, size, 3), np.uint8)
    img[:] = (24, 60, 32)  # felt green background
    c, r = size // 2, int(size * 0.42)
    cv2.circle(img, (c, c), r, (15, 15, 15), -1)                 # black ball
    cv2.circle(img, (c, c), int(r * 0.52), (255, 255, 255), -1)  # number circle
    font = cv2.FONT_HERSHEY_SIMPLEX
    scale = size / 300
    text = "8"
    (tw, th), _ = cv2.getTextSize(text, font, scale * 2, int(4 * scale) + 1)
    cv2.putText(img, text, (c - tw // 2, c + th // 2), font, scale * 2, (20, 20, 20),
                int(4 * scale) + 1, cv2.LINE_AA)
    cv2.circle(img, (c - r // 3, c - r // 3), r // 8, (200, 200, 200), -1)  # highlight
    out = os.path.join(HERE, "..", f"icon-{size}.png")
    cv2.imwrite(out, img)
    print("wrote", os.path.basename(out))


def main():
    scene = SyntheticScene()
    base = int(time.time())

    # fake live-stream frames (slight variation between each)
    frames = []
    for i in range(6):
        scene.last_move = 0  # force a ball move per frame for variety
        img = scene.frame()
        name = f"frames/frame_{i}.jpg"
        save(img, name)
        frames.append(f"demo/{name}")

    # sample settled states for History/Place
    states = []
    for i in range(6):
        scene.last_move = 0
        img = scene.frame()
        name = f"states/state_{i+1:04d}.jpg"
        save(img, name)
        states.append({"file": os.path.basename(name),
                       "epoch": base - (6 - i) * 90,
                       "url": f"demo/{name}"})

    manifest = {"demo_frames": frames,
                "game": {"id": "DEMO-GAME", "states": states}}
    with open(os.path.join(HERE, "manifest.json"), "w") as f:
        json.dump(manifest, f, indent=2)
    print("wrote manifest.json")

    make_icon(192)
    make_icon(512)


if __name__ == "__main__":
    main()
