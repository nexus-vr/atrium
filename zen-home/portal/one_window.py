"""The desktop as another computer sees it: one window at a time, the one with the keyboard, as
large as it fits in the middle of a screen of SIZE."""
import json
import os

RUNTIME = os.environ.get("XDG_RUNTIME_DIR", f"/run/user/{os.getuid()}")
WINDOWS = os.path.join(RUNTIME, "zen-windows.json")
LOCKED = os.path.join(RUNTIME, "zen-locked")  # there while the screen is locked
SIZE = 1600, 1000


def windows():
    try:
        with open(WINDOWS) as file:
            return json.load(file)
    except (OSError, ValueError):
        return []


def focused():
    return next((w for w in windows() if w["focused"]), None)


def may_show(window):
    """Apps and the launcher; not a box, which could ask for a password."""
    return window["kind"] in ("app", "launcher") and window["app_id"] != "gcr-prompter"


def spot(window, x, y):
    """What is at (x, y) of the screen, in the window's own pixels."""
    width, height = window["width"], window["height"]
    scale = min(SIZE[0] / width, SIZE[1] / height)
    return width / 2 + (x - SIZE[0] / 2) / scale, height / 2 + (y - SIZE[1] / 2) / scale
