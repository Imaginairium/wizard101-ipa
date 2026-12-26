#!/usr/bin/env python3
"""Builds madeira/Wizard101.madeirasetup, the settings file Madeira imports for Wizard101.

The format is Madeira's own (app/Madeira/GameSetupShare.swift, version 1). Touch
buttons are laid out in points on an iPhone 17 screen, then stored as fractions,
so they also land sensibly on other phones.
"""
import json
import uuid
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "madeira" / "Wizard101.madeirasetup"

# iPhone 17, landscape, in points: 62 at each side (notch) and 21 at the bottom are unsafe.
WIDTH, HEIGHT = 874, 402

KEYS = {"esc": 0x1B, "space": 0x20}


def key(name):
    return {"key": {"_0": KEYS.get(name, ord(name.upper()) if len(name) == 1 else None)}}


def plain(name):
    return {name: {}}


def control(name, action, x, y, scale, **extra):
    return {
        # A fixed id per button keeps the built file identical between runs.
        "id": str(uuid.uuid5(uuid.NAMESPACE_URL, "wizard101-mobile/" + name)).upper(),
        "nx": round(x / WIDTH, 4), "ny": round(y / HEIGHT, 4), "scale": scale, "action": action, **extra,
    }


CONTROLS = [
    control("move", plain("joystickWASD"), 122, 321, 1.5),
    # Holding the right mouse button and dragging turns the camera; one finger does both here.
    control("camera", plain("mouseRight"), 764, 180, 1.3, dragMouse=True, tint="8E5BD6"),
    control("interact", key("x"), 772, 272, 1.0, tint="5CC24D"),
    control("jump", key("space"), 696, 246, 0.85),
    control("options", key("esc"), 90, 30, 0.7),
    control("map", key("m"), 142, 30, 0.7),
    control("backpack", key("b"), 194, 30, 0.7),
    control("deck", key("p"), 246, 30, 0.7),
    control("quests", key("q"), 298, 30, 0.7),
    control("keyboard", plain("keyboardToggle"), 350, 30, 0.7),
]

# Bluetooth controller: Wizard101 on PC is played with keyboard and mouse, so the pad acts as both.
# Left stick is WASD and right stick is the mouse by Madeira's defaults.
CONTROLLER = {
    "A": plain("mouseLeft"), "B": key("esc"), "X": key("x"), "Y": key("space"),
    "LT": plain("mouseRight"), "RT": plain("mouseLeft"),
    "Menu": key("esc"), "View": key("m"),
    "D↑": key("p"), "D↓": key("b"), "D←": key("q"), "D→": key("c"),
}

SETUP = {
    "format": "madeira-setup",
    "version": 1,
    "title": "Wizard101",
    "program": "playwizard101.exe",
    "entry": {
        # PlayWizard101.exe hands these to the game client, which shows its own login screen.
        "arguments": "-L login.us.wizard101.com 12000",
        "resolution": "1280x720",
        "display": "fit",
        "fpsMode": 1,  # 60 fps cap
        "landscape": "on",
        "touchControls": True,
        "controlOpacity": 0.55,
        "controls": CONTROLS,
        "controllerMode": "keys",
        "controllerBinds": CONTROLLER,
    },
    "config": "\n".join([
        "# Wizard101. Madeira 0.3.6 turns this on by itself for WizardGraphicalClient.exe;",
        "# written out so it stays on if automatic game fixes are switched off.",
        "env.DXMT_LAYER_FORMAT_SAFE = 1",
        "",
    ]),
    "switches": {},
    "iniFiles": [],
}

if __name__ == "__main__":
    OUT.parent.mkdir(exist_ok=True)
    OUT.write_text(json.dumps(SETUP, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(OUT)
