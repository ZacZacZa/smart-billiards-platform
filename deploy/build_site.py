#!/usr/bin/env python3
"""Build the Smart Billiards web app bundle.

Outputs:
  site/   -> upload this folder to Neocities (manual drag-and-drop,
             same flow as Dungeon Darts). Includes demo assets so the
             hosted copy is fully browsable without hardware.
  www_sd/ -> copy this folder's CONTENTS to the SD card /www directory
             (the Camera Box serves it at http://192.168.4.1).

Usage:  python deploy/build_site.py
"""
import os
import shutil

ROOT = os.path.normpath(os.path.join(os.path.dirname(__file__), ".."))
WEBAPP = os.path.join(ROOT, "webapp")
SITE = os.path.join(ROOT, "site")
WWW_SD = os.path.join(ROOT, "www_sd")

# files the app needs at runtime (generator scripts stay out of the bundle)
APP_FILES = [
    "index.html", "style.css", "api.js", "app.js",
    "manifest.webmanifest", "sw.js", "icon-192.png", "icon-512.png",
    "demo",
]
# demo assets are pointless on the box (it has a real camera) — keep SD lean
SD_SKIP = {"demo", "sw.js"}


def build(target, skip):
    if os.path.isdir(target):
        shutil.rmtree(target)
    os.makedirs(target)
    for name in APP_FILES:
        if name in skip:
            continue
        src = os.path.join(WEBAPP, name)
        dst = os.path.join(target, name)
        if os.path.isdir(src):
            shutil.copytree(src, dst)
        else:
            shutil.copy2(src, dst)
    print(f"built {target}/  ({sum(len(f) for _, _, f in os.walk(target))} files)")


if __name__ == "__main__":
    build(SITE, skip=set())
    build(WWW_SD, skip=SD_SKIP)
    print("\nNext steps:")
    print("  Neocities: upload site/ contents at neocities.org/dashboard")
    print("  SD card:   copy www_sd/ contents into the card's /www folder")
