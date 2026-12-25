"""One sign for each time your screen is recorded (red) or shared (orange),
with how long already; press it to stop. zen-sharing.json says what goes on."""
import json
import os
import time

from gi.repository import Gio, GLib, Gtk

import apps
from indicators import Sign

FILE = os.path.join(apps.RUNTIME, "zen-sharing.json")


class Sharing(Gtk.Box):
    def __init__(self, bar):
        super().__init__()
        self.bar, self.signs, self.timer = bar, [], 0
        self.recording = None   # since when, if only the word "recording" told us
        self.file = Gio.File.new_for_path(FILE).monitor_file(Gio.FileMonitorFlags.WATCH_MOVES, None)
        self.file.connect("changed", lambda *_: self.read())
        self.read()

    def read(self):
        try:
            with open(FILE) as file:
                entries = json.load(file)
        except (OSError, ValueError):
            entries = []
        if not entries and self.recording:
            entries = [{"kind": "record", "since": self.recording, "stop": "record"}]
        old = {json.dumps(sign.about): sign for sign in self.signs}
        self.signs = []
        for entry in entries:
            sign = old.pop(json.dumps(entry), None)  # (it may be pressed just now)
            if sign is None:
                sign = Sign(lambda e=entry: apps.desktop(e["stop"]),
                            "red" if entry.get("kind") == "record" else "warm")
                sign.about = entry
                self.append(sign)
            self.signs.append(sign)
        for sign in old.values():
            self.remove(sign)
        self._time()
        if self.signs and not self.timer:
            self.timer = GLib.timeout_add_seconds(1, self._time)

    def _time(self):
        for sign in self.signs:
            entry = sign.about
            red, who = entry.get("kind") == "record", entry.get("who")
            what = entry.get("what") or "What you see"
            what = "what you see" if what == "What you see" else f"“{what}”"
            seconds = max(0, int(time.time() - entry.get("since", time.time())))
            clock = f"{seconds // 60}:{seconds % 60:02}" if seconds < 3600 else \
                f"{seconds // 3600}:{seconds // 60 % 60:02}:{seconds % 60:02}"
            sign.say("media-record-symbolic" if red else "screen-shared-symbolic",
                     (f"{who} {'records' if red else 'sees'} {what}" if who else f"Recording {what}")
                     + ": press to stop", clock)
        if not self.signs:
            self.timer = 0
        return bool(self.signs)

    def told(self, on):
        """The word "recording", from a desktop service that writes no file."""
        self.recording = time.time() if on else None
        self.read()


def create(bar):
    bar.sharing = Sharing(bar)
    return bar.sharing
