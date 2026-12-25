"""logind: its requests to lock and unlock, going to sleep, and who holds off
sleep and the idle lock ("Keep awake" among them)."""
import os
import signal
import subprocess

from gi.repository import Gio, GLib

import rows

LOGIN, PATH = "org.freedesktop.login1", "/org/freedesktop/login1"
NOW = Gio.DBusCallFlags.NONE


class Login(rows.Watched):
    def __init__(self, lock, unlock):
        super().__init__()
        self.bus = None
        self.idle_held = None   # somebody holds off the idle lock
        self.awake = None       # the process that does it for "Keep awake"
        self.others = []        # programs that keep the PC awake

        def session(bus, result):
            try:
                path = bus.call_finish(result).unpack()[0]
            except GLib.Error:
                return
            for name, run in (("Lock", lock), ("Unlock", unlock)):
                bus.signal_subscribe(LOGIN, LOGIN + ".Session", name, path, None,
                                     Gio.DBusSignalFlags.NONE, lambda *_, r=run: r())

        def ready(_source, result):
            try:
                self.bus = bus = Gio.bus_get_finish(result)
            except GLib.Error:
                return
            own = os.environ.get("XDG_SESSION_ID")
            if own:
                bus.call(LOGIN, PATH, LOGIN + ".Manager", "GetSession", GLib.Variant("(s)", (own,)),
                         None, NOW, 5000, None, session)
            # going to sleep: it wakes up locked
            bus.signal_subscribe(LOGIN, LOGIN + ".Manager", "PrepareForSleep", PATH, None,
                                 Gio.DBusSignalFlags.NONE,
                                 lambda *a: a[-1].unpack()[0] and lock())
            bus.signal_subscribe(LOGIN, "org.freedesktop.DBus.Properties", "PropertiesChanged",
                                 PATH, None, Gio.DBusSignalFlags.NONE, lambda *_: self.look())
            self.look()
        Gio.bus_get(Gio.BusType.SYSTEM, None, ready)

    def look(self):
        def got(bus, result):
            try:
                holders = bus.call_finish(result).unpack()[0]
            except GLib.Error:
                return
            idle = [who for what, who, _why, mode, _uid, _pid in holders
                    if mode.startswith("block") and "idle" in what.split(":")]
            self.idle_held, self.others = bool(idle), sorted(set(idle) - {"Atrium"})
            self.awake = next((pid for _what, who, why, _mode, uid, pid in holders
                               if (who, why, uid) == ("Atrium", "Keep awake", os.getuid())), None)
            self.touch()
        self.bus.call(LOGIN, PATH, LOGIN + ".Manager", "ListInhibitors", None, None, NOW, 5000,
                      None, got)

    def switch_awake(self):
        """By a process of its own, so it outlives a restart of the bar."""
        if self.awake:
            os.kill(self.awake, signal.SIGTERM)
        else:
            subprocess.Popen(["systemd-inhibit", "--what=idle:sleep", "--who=Atrium",
                              "--why=Keep awake", "sleep", "infinity"], start_new_session=True)
