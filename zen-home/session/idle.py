"""How long you have been away, for whoever asks (org.gnome.Mutter.IdleMonitor), and what comes of
it: the room dims 30 seconds before the screen locks; the PC goes to sleep as set in Settings."""
import json
import math
import os
import signal
import time

from bus import (LOGIND, RUNTIME, SESSION, SYSTEM, Notice, Object, changes, control, forbidden,
                 hear, own, properties, settings, sleep)
from gi.repository import Gio, GLib

ZEN = os.path.join(RUNTIME, "zen-shell.json")
MOVED = .02, .05    # metres and radians the head moves when somebody wears it (as in Zen)
MINUTES = os.path.join(os.environ.get("XDG_CONFIG_HOME") or os.path.expanduser("~/.config"),
                       "zen-desktop", "lock-idle-minutes")  # the bar's "Lock when idle"
USUAL = 10          # if you never chose any (as in bar/zen-bar)
DIM = 30            # seconds before the lock
DARK = .35          # how much light is left, as while a film plays (zen/zns/src/home.c)


class Watch:
    """away() after so many seconds without you, each time; then back() when you return."""

    def __init__(self, seconds, away=lambda: None, back=None):
        self.seconds, self.away, self.back = seconds, away, back
        self.over = None  # since when you were away as it happened


class Idle:
    def __init__(self):
        self.since = time.monotonic()  # when you last did something
        self.blind = False  # nobody says whether you do
        self.free = 0       # when the last app stopped keeping the session awake
        self.held = ""      # what logind may not do now: "idle:sleep"
        self.pose = None
        self.watches = set()
        self.timer = 0

    def seconds(self):
        """Zen says when you last did something ("active", in time.monotonic's seconds). An older
        one only says where your head is."""
        now = time.monotonic()
        try:
            with open(ZEN) as file:
                zen = json.load(file)
        except (OSError, ValueError):
            return now - self.since
        pose = zen.get("head"), zen.get("forward")
        self.blind = "active" not in zen and not zen.get("immersive")
        if zen.get("awake"):  # a film in a window you can see
            self.free = now
        if "active" in zen:
            self.since = max(self.since, zen["active"])
        elif not zen.get("immersive") or self.pose is None or any(
                math.dist(*two) >= far for *two, far in zip(pose, self.pose, MOVED)):
            self.pose, self.since = pose, now
        return now - self.since

    def touch(self):
        """As if you had just done something."""
        self.since = time.monotonic()

    def hold(self, held):
        """An app plays a film: the time starts again when it is over."""
        if "idle" in self.held and "idle" not in held:
            self.free = time.monotonic()
        self.held = held
        self.look()

    def add(self, watch):
        self.watches.add(watch)
        GLib.idle_add(self.look)
        return watch

    def drop(self, watch):
        self.watches.discard(watch)

    def look(self):
        """Every few seconds; often while somebody waits for you to come back."""
        if self.timer:
            GLib.source_remove(self.timer)
            self.timer = 0
        away = min(self.seconds(), time.monotonic() - self.free)
        for one in list(self.watches):
            if one.over is not None and self.since > one.over:
                one.over = None
                if one.back:
                    one.back()
            elif one.over is None and away >= one.seconds and "idle" not in self.held:
                one.over = self.since
                one.away()
        if self.watches:
            wait = min([5, *(one.seconds - away for one in self.watches if one.over is None)])
            if any(one.over is not None and one.back for one in self.watches):
                wait = min(wait, .25)
            self.timer = GLib.timeout_add(max(50, int(wait * 1000) + 1), self._again)
        return False

    def _again(self):
        self.timer = 0
        return self.look()


idle = Idle()


class Monitor(Object):
    """Mutter's, for apps."""
    XML = """<interface name="org.gnome.Mutter.IdleMonitor">
      <method name="GetIdletime"><arg type="t" direction="out"/></method>
      <method name="AddIdleWatch"><arg type="t" direction="in"/><arg type="u" direction="out"/>
      </method>
      <method name="AddUserActiveWatch"><arg type="u" direction="out"/></method>
      <method name="RemoveWatch"><arg type="u" direction="in"/></method>
      <method name="ResetIdletime"/>
      <signal name="WatchFired"><arg type="u"/></signal></interface>"""

    def __init__(self):
        super().__init__("/org/gnome/Mutter/IdleMonitor/Core")
        self.count, self.watches = 0, {}  # number -> (whose, Watch)
        hear(SESSION, "org.freedesktop.DBus", "org.freedesktop.DBus", "NameOwnerChanged",
             lambda _path, values: values[2] or self._left(values[0]))

    def _left(self, whose):
        for number in [n for n, (sender, _watch) in self.watches.items() if sender == whose]:
            self.RemoveWatch(number)

    def _add(self, whose, make):
        self.count += 1
        number = self.count
        self.watches[number] = whose, idle.add(make(
            lambda: self.tell("WatchFired", "(u)", number, to=whose)))
        return number

    def GetIdletime(self):
        return int(idle.seconds() * 1000)

    def AddIdleWatch(self, milliseconds, sender):
        return self._add(sender, lambda fire: Watch(milliseconds / 1000, fire))

    def AddUserActiveWatch(self, sender):
        def once(fire):
            return Watch(0, back=lambda: (fire(), self.RemoveWatch(number)))
        number = self._add(sender, once)
        return number

    def RemoveWatch(self, number):
        if number in self.watches:
            idle.drop(self.watches.pop(number)[1])

    def ResetIdletime(self):
        idle.touch()


class Monitors(Object):
    """Where GNOME's library looks for it."""
    XML = """<interface name="org.freedesktop.DBus.ObjectManager">
      <method name="GetManagedObjects"><arg type="a{oa{sa{sv}}}" direction="out"/></method>
    </interface>"""

    def __init__(self):
        super().__init__("/org/gnome/Mutter/IdleMonitor")

    def GetManagedObjects(self):
        return {"/org/gnome/Mutter/IdleMonitor/Core": {"org.gnome.Mutter.IdleMonitor": {}}}


def room(dark):
    """Dims the room as Zen does for a film, if the room says it can; False if a film is on."""
    try:
        with open(os.path.join(RUNTIME, "zennist.pid")) as file:
            pid, words = file.read().split(None, 1)
        level = os.path.join(RUNTIME, "zennist-brightness")
        if "dim" not in words or dark and os.path.exists(level) \
                and float(open(level).read()) < 1:
            return False
        with open(level, "w") as file:
            file.write(f"{DARK if dark else 1:.2f}\n")
        os.kill(int(pid), signal.SIGUSR2)
        return True
    except (OSError, ValueError):
        return False


class Away:
    """What happens when nobody is there."""

    def __init__(self):
        self.session = settings("org.gnome.desktop.session")
        self.saver = settings("org.gnome.desktop.screensaver")
        self.power = settings("org.gnome.settings-daemon.plugins.power", lambda _key: self.plan())
        self.watches, self.dark, self.notice, self.battery = [], False, None, False
        self.later = 0
        for there, keys in ((self.session, ["idle-delay"]),
                            (self.saver, ["lock-enabled", "lock-delay"])):
            for key in keys if there else []:
                there.connect("changed::" + key, self._chosen)
        os.makedirs(os.path.dirname(MINUTES), exist_ok=True)
        self.file = Gio.File.new_for_path(MINUTES).monitor_file(Gio.FileMonitorFlags.NONE, None)
        self.file.connect("changed", lambda _file, _path, _other, what:
                          what == Gio.FileMonitorEvent.CHANGES_DONE_HINT and self._written())
        self.minutes = self._read()
        self.rules = settings("org.gnome.desktop.lockdown", lambda _key: self._lock_after())
        self._lock_after()

        properties(SYSTEM, *LOGIND, lambda all_: idle.hold(all_.get("BlockInhibited", "")))
        changes(SYSTEM, *LOGIND, self._held)
        upower = "org.freedesktop.UPower", "/org/freedesktop/UPower", "org.freedesktop.UPower"
        properties(SYSTEM, *upower, self._source)
        changes(SYSTEM, *upower, self._source)
        hear(SYSTEM, LOGIND[0], LOGIND[2], "PrepareForSleep",
             lambda _path, values: values[0] or idle.touch())
        self.plan()

    # --- "Lock when idle" on the bar and GNOME's Settings say the same: the one you changed last ---

    @staticmethod
    def _read():
        try:
            with open(MINUTES) as file:
                return max(0, int(file.read()))
        except (OSError, ValueError):
            return USUAL

    def _lock_after(self):
        control(f"idle-lock {0 if forbidden('lock-screen') else self.minutes}")

    def _gnome(self):
        """GNOME's screen goes black after a while and locks a little later."""
        if not self.session or not self.saver:
            return self.minutes
        delay = self.session.get_uint("idle-delay")
        if not delay or not self.saver.get_boolean("lock-enabled"):
            return 0
        return math.ceil((delay + self.saver.get_uint("lock-delay")) / 60)

    def _chosen(self, *_):
        """In Settings; several at once count as one."""
        def now():
            self.later = 0
            if self._gnome() != self.minutes:
                self.minutes = self._gnome()
                with open(MINUTES, "w") as file:
                    file.write(str(self.minutes))
                self._lock_after()
            self.plan()
            return False
        if self.later:
            GLib.source_remove(self.later)
        self.later = GLib.timeout_add(300, now)

    def _written(self):
        """On the bar."""
        if self._read() == self.minutes:
            return
        self.minutes = self._read()
        self._lock_after()
        if self.session and self.saver and self._gnome() != self.minutes:
            self.session.set_uint("idle-delay", self.minutes * 60)
            self.saver.set_uint("lock-delay", 0)
            if self.minutes:
                self.saver.set_boolean("lock-enabled", True)
        self.plan()

    # --- dark, then locked (Zen does that), then asleep ---

    def plan(self):
        for one in self.watches:
            idle.drop(one)
        away = self.minutes * 60 or (self.session.get_uint("idle-delay") if self.session else 0)
        self.watches = [Watch(max(1, away - DIM), self._dim, self._bright)] if away else []
        if self.power:
            source = "battery" if self.battery else "ac"
            how = self.power.get_string(f"sleep-inactive-{source}-type")
            after = self.power.get_int(f"sleep-inactive-{source}-timeout")
            if how in ("suspend", "hibernate") and after > 0:
                self.watches += [Watch(after * .8, self._warn, self._bright),
                                 Watch(after, lambda: self._sleep(how))]
        for one in self.watches:
            idle.add(one)
        if not self.watches:
            self._bright()

    def _held(self, changed):
        if "BlockInhibited" in changed:
            idle.hold(changed["BlockInhibited"])
            self.plan()

    def _source(self, changed):
        if changed.get("OnBattery", self.battery) != self.battery:
            self.battery = changed["OnBattery"]
            self.plan()

    def _dim(self):
        self.dark = self.dark or room(True)

    def _bright(self):
        if self.dark:
            self.dark = False
            room(False)
        if self.notice:
            self.notice.close()
            self.notice = None

    def _warn(self):
        if not self.notice and "sleep" not in idle.held:
            self.notice = Notice("The computer goes to sleep soon", "You seem to be away.",
                                 "weather-clear-night-symbolic")

    def _sleep(self, how):
        if "sleep" not in idle.held:
            sleep(how.capitalize())


def start(_quit):
    global kept
    kept = Monitor(), Monitors(), Away()
    own("org.gnome.Mutter.IdleMonitor")
