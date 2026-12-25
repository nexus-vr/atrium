"""A window whose app doesn't answer (Zen says so): wait, or force it to quit? The question goes by
itself when the app answers again, as in GNOME."""
import os
import signal

from common import WINDOWS, Gio, Panel, windows

app = None
asked = {}  # window ID -> its question


def _stuck(number):
    return next((w for w in windows() if w["id"] == number and w.get("stuck")), None)


class NotResponding(Panel):
    def __init__(self, window):
        super().__init__(app, "Not responding", 440, cancel=self._gone)
        self.number, title = window["id"], window.get("title") or window.get("app_id") or "This app"
        self.label(f"“{title if len(title) < 50 else title[:48] + '…'}” isn’t responding",
                   "panel-title")
        self.label("You can wait a little for it to go on, or force it to quit. What you haven’t "
                   "saved in it would be lost.")
        _force, wait = self.buttons(("Force quit", "panel-danger", self._force),
                                    ("Wait", "", self.close))
        wait.grab_focus()
        self.watch = Gio.File.new_for_path(WINDOWS).monitor_file(Gio.FileMonitorFlags.WATCH_MOVES)
        self.watch.connect("changed", lambda *_: _stuck(self.number) or self.close())

    def _force(self):
        if window := _stuck(self.number):
            os.kill(window["x11_pid"] if window.get("x11") else window["pid"], signal.SIGKILL)
        self.close()

    def _gone(self):
        self.watch.cancel()
        asked.pop(self.number, None)


def not_responding(number):
    if int(number) not in asked and (window := _stuck(int(number))):
        asked[window["id"]] = NotResponding(window)
        asked[window["id"]].present()


def start(shell):
    global app
    app = shell


WORDS = {"not-responding": not_responding}
