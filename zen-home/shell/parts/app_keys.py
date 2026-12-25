"""Shortcuts of apps (portal/shortcuts.py): their keys go into Zen's table after GNOME's own, and
what is pressed goes back to the portal, also when it is let go."""
import itertools
import json
import os

from common import RUNTIME, Gio, GLib

PATH = os.path.join(RUNTIME, "zen-app-keys.json")
keys = {}  # number -> (accelerator, the app's session, its name for the shortcut)
held = {}  # number -> 1 while it is held; -1: let go before we heard that it was pressed
numbers = itertools.count()


def tell(number, down):
    shell.get_dbus_connection().emit_signal(
        None, "/dev/atrium/Shell", "dev.atrium.Shell", "AppKey",
        GLib.Variant("(ssb)", (*keys[number][1:], down)))


def read(*_):
    try:
        with open(PATH) as file:
            now = [tuple(key) for key in json.load(file)]
    except (OSError, ValueError):
        now = []
    for number in [number for number, key in keys.items() if key not in now]:
        if held.pop(number, 0) > 0:
            tell(number, False)
        del keys[number]
    for key in now:
        if key not in keys.values():
            keys[next(numbers)] = key
    shell.shortcuts.apps = {key[0]: f"!app-key:{number}" for number, key in keys.items()}
    shell.shortcuts.schedule()


def pressed(text):
    """NUMBER, and NUMBER:up when it is let go; a quick one may come the other way round."""
    number, _, up = text.partition(":")
    number = int(number)
    if number in keys:
        held[number] = max(-1, min(1, held.get(number, 0) + (-1 if up else 1)))
        if not up:
            tell(number, True)
        if held[number] == 0:
            tell(number, False)


def start(desktop_service):
    global shell, monitor
    shell = desktop_service
    monitor = Gio.File.new_for_path(PATH).monitor_file(Gio.FileMonitorFlags.WATCH_MOVES, None)
    monitor.connect("changed", read)
    read()


WORDS = {"app-key": pressed}
