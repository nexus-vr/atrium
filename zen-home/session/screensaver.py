"""The lock, for everybody but Zen and its panel: apps ask by org.gnome.ScreenSaver, and the PC
only goes to sleep once the screen is locked."""
import json
import os
import time

from bus import (LOCKED, LOGIND, RUNTIME, SYSTEM, Object, control, forbidden, hear, inhibit, own,
                 settings, watch)
from gi.repository import Gio, GLib

saver = settings("org.gnome.desktop.screensaver")


def locked():
    return os.path.exists(LOCKED)


def panel():
    """Is the lock's panel to be seen?"""
    try:
        with open(os.path.join(RUNTIME, "zen-windows.json")) as file:
            return locked() and any(w.get("app_id") == "dev.atrium.Lock" for w in json.load(file))
    except (OSError, ValueError):
        return False


def lock(done=lambda: None, seconds=3):
    """Locks the screen; done() once it is, or after some seconds in any case."""
    if forbidden("lock-screen"):
        done()
        return
    control("screen-lock on")
    end = time.monotonic() + seconds

    def look():
        if panel() or time.monotonic() > end:
            done()
            return False
        return True
    if look():
        GLib.timeout_add(50, look)


class Saver(Object):
    XML = """<interface name="org.gnome.ScreenSaver">
      <method name="Lock"/>
      <method name="GetActive"><arg type="b" direction="out"/></method>
      <method name="SetActive"><arg type="b" direction="in"/></method>
      <method name="GetActiveTime"><arg type="u" direction="out"/></method>
      <signal name="ActiveChanged"><arg type="b"/></signal>
      <signal name="WakeUpScreen"/></interface>"""

    def __init__(self):
        super().__init__("/org/gnome/ScreenSaver")
        self.active = locked()
        self.monitor = Gio.File.new_for_path(LOCKED).monitor_file(Gio.FileMonitorFlags.NONE, None)
        self.monitor.connect("changed", lambda *_: self._look())

    def _look(self):
        if self.active != locked():
            self.active = not self.active
            self.tell("ActiveChanged", "(b)", self.active)

    def Lock(self):
        invocation = self.invocation
        lock(lambda: invocation.return_value(None))
        return self.LATER

    def GetActive(self):
        return locked()

    def SetActive(self, on):
        """Off: no. Only your password opens the lock."""
        if on:
            lock()

    def GetActiveTime(self):
        return int(time.time() - os.path.getmtime(LOCKED)) if locked() else 0


class Sleep:
    """Holds up logind for the moment the lock needs."""

    def __init__(self):
        self.file = None
        watch(SYSTEM, LOGIND[0], self._hold)
        hear(SYSTEM, LOGIND[0], LOGIND[2], "PrepareForSleep",
             lambda _path, values: self._before() if values[0] else self._hold())

    def _hold(self):
        def got(file):
            self._let_go()
            self.file = file
        inhibit("sleep", "Locks the screen", "delay", got)

    def _let_go(self):
        if self.file is not None:
            os.close(self.file)
            self.file = None

    def _before(self):
        if saver and saver.get_boolean("ubuntu-lock-on-suspend"):
            lock(self._let_go)
        else:
            self._let_go()


def start(_quit):
    global kept
    kept = Saver(), Sleep()
    own("org.gnome.ScreenSaver")
