"""Breaks for eyes and legs, and a limit for the day, as set in Settings > Wellbeing.

A headset moves all the time while you wear it: time worn is time at the screen. So a break that you
"Take" runs by itself; taking the headset off for long enough is one, too."""
import atexit
import json
import os
import subprocess
import time

from bus import LOCKED, Notice, Object, control, own, settings
from gi.repository import GLib
from idle import idle, room

SETTINGS = "org.gnome.desktop.break-reminders"
AWAY = 10                # so many seconds without you, and a break that is due has begun
SOON, LATE = 120, 60     # seconds: "a break soon", "overdue"
WHAT = {"eyesight": ("eyesight break", "Look at something far away for {}, best without the headset."),
        "movement": ("movement break", "Take the headset off and move around for {}.")}
DELAY, SKIP, TAKE = ("delay", "Delay"), ("skip", "Skip"), ("take", "Take it now")
ICON = "org.gnome.Settings-wellbeing-symbolic"
DISABLED, ACTIVE, IDLE, BREAK, DUE = range(5)  # as GNOME Shell tells it on D-Bus


def span(seconds):
    if seconds > 60:
        return f"{-(-seconds // 60):.0f} minutes"
    return "a minute" if seconds > 50 else f"{max(1, -(-seconds // 10)) * 10:.0f} seconds"


class Breaks(Object):
    XML = """<interface name="org.gnome.Shell.ScreenTime">
      <property name="State" type="u" access="read"/>
      <property name="LastBreakEndTime" type="t" access="read"/></interface>"""

    def __init__(self):
        super().__init__("/org/gnome/Shell/ScreenTime")
        self.kinds = {}   # those that are on -> their settings
        self.last = {}    # kind -> when its last break was over
        self.running = None  # (kind, its end, does it run although you are there?)
        self.dark = False
        self.told, self.notice = None, None
        self.State, self.LastBreakEndTime, self.timer = DISABLED, 0, 0
        self.before = self.now()
        self.chosen = settings(SETTINGS, lambda _key: self._choose())
        self._choose()

    @staticmethod
    def now():
        """Goes on while the PC sleeps, and doesn't jump when its clock is set."""
        return time.clock_gettime(time.CLOCK_BOOTTIME)

    def _choose(self):
        on = [kind for kind in self.chosen.get_strv("selected-breaks") if kind in WHAT]
        self.kinds = {kind: self.kinds.get(kind) or settings(f"{SETTINGS}.{kind}") for kind in on}
        self.last = {kind: self.last.get(kind, self.now()) for kind in on}
        if not on or self.running and self.running[0] not in on:
            self._end()
        if not on:
            self._state(DISABLED)
        elif not self.timer:
            self.before = self.now()
            self.timer = GLib.timeout_add_seconds(1, self._tick)

    def _get(self, kind, key):
        return self.kinds[kind].get_uint(key + "-seconds")

    def _wants(self, kind, key):
        return self.kinds[kind].get_boolean(key)

    def _state(self, state):
        if state != self.State:
            self.State = state
            self.tell_changed(State=GLib.Variant("u", state))

    def _tick(self):
        if not self.kinds:
            self.timer = 0
            return False
        now = self.now()
        away = max(idle.seconds(), now - self.before)  # (the PC slept: nobody was there)
        self.before = now
        if self.running:
            self._go_on(now, away)
            return True
        for kind in self.kinds:  # away for long enough, told to or not
            if away >= max(AWAY, self._get(kind, "duration")):
                self.last[kind] = now
        due = {kind: now - self.last[kind] - self._get(kind, "interval") for kind in self.kinds}
        late = [kind for kind in due if due[kind] >= 0]
        kind = max(late, key=lambda kind: self._get(kind, "duration")) if late \
            else max(due, key=due.get)
        long = self._get(kind, "duration")
        if late and away >= min(AWAY, long):
            self._begin(kind, now - away + long, False)
            return True
        self._state(DUE if late else IDLE if away >= AWAY else ACTIVE)
        name, text = WHAT[kind]
        if not late:
            self._soon(kind, -due[kind])
        elif due[kind] < LATE or not self._wants(kind, "notify-overdue"):
            self._say(kind, f"Time for {'an' if name[0] in 'aeiou' else 'a'} {name}",
                      text.format(span(long)), DELAY, TAKE)
        else:
            self._say(kind, f"{name.capitalize()} overdue",
                      f"It was due {span(due[kind] // 60 * 60)} ago.", DELAY, TAKE)
        return True

    def _soon(self, kind, left):
        if left <= 60 and self._wants(kind, "countdown"):
            self._say(kind, f"{WHAT[kind][0].capitalize()} in {span(left)}", "", DELAY, SKIP)
        elif left <= SOON and self._wants(kind, "notify-upcoming"):
            self._say(kind, f"{WHAT[kind][0].capitalize()} soon", f"In {span(SOON)}.", DELAY, SKIP)
        else:
            self._quiet()

    # --- the break itself ----------------------------------------------------------

    def _begin(self, kind, end, taken):
        self.running = kind, end, taken
        if self._wants(kind, "lock-screen"):
            control("screen-lock on")
        elif self._wants(kind, "fade-screen"):
            self.dark = room(True)
        self._state(BREAK)

    def _go_on(self, now, away):
        kind, end, taken = self.running
        if now >= end:
            for one in self.kinds:
                if self._get(one, "duration") <= self._get(kind, "duration"):
                    self.last[one] = now
            if self._wants(kind, "play-sound"):
                subprocess.Popen(["canberra-gtk-play", "-i", "complete"], stdin=subprocess.DEVNULL,
                                 stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            self.LastBreakEndTime = int(time.time())
            self.tell_changed(LastBreakEndTime=GLib.Variant("t", self.LastBreakEndTime))
            self._end()
        elif not taken and away < AWAY / 2:  # back too early
            self._end()
        else:
            self._say(kind, WHAT[kind][0].capitalize(), f"{span(end - now).capitalize()} left.")

    def _end(self):
        self.running = None
        if self.dark:
            self.dark = False
            room(False)
        self._quiet()

    # --- the notice ------------------------------------------------------------------

    def _say(self, kind, title, text, *actions):
        """One notice all the time; it comes in front of you with a new title, if you want that."""
        if (title, text) == self.told:
            return
        loud = self._wants(kind, "notify") and (self.told is None or title != self.told[0])
        self.told = title, text
        self.notice = Notice(title, text, ICON,
                             (("default", ""), *actions), lambda what: self._answer(kind, what),
                             {"urgency": GLib.Variant("y", int(loud)),
                              "desktop-entry": GLib.Variant("s", "gnome-wellbeing-panel")},
                             instead=self.notice, on_away=lambda: self._answer(kind, "skip"))

    def _quiet(self):
        self.told = None
        if self.notice:
            self.notice.close()
            self.notice = None

    def _answer(self, kind, what):
        if what == "default":
            subprocess.Popen(["gnome-control-center", "wellbeing"], stdin=subprocess.DEVNULL)
            return
        now = self.now()
        if what == "take":
            self._quiet()
            self._begin(kind, now + self._get(kind, "duration"), True)
            return
        self._end()
        for one in self.kinds:
            if one == kind or now - self.last[one] >= self._get(one, "interval"):
                self.last[one] = now if what == "skip" else self.last[one] + self._get(one, "delay")


# --- the day -------------------------------------------------------------------------

# [{"oldState": 0, "newState": 1, "wallTimeSecs": seconds}]: from then on you were there (1) or not.
# GNOME's own file; Settings draws the days from it.
HISTORY = os.path.join(GLib.get_user_data_dir(), "gnome-shell", "session-active-history.json")
KEEP = 14 * 7 * 24 * 3600
GONE = 60          # seconds without you that don't count any more
WARN = 600         # seconds before the limit


class Day:
    def __init__(self):
        self.limits = settings("org.gnome.desktop.screen-time-limits", lambda _key: self.tick())
        self.history, self.here = [], False
        self.warned = self.reached = self.grey = False
        self.seen = time.time()
        if self.limits.get_boolean("history-enabled"):
            self.history = self._read()
        atexit.register(lambda: self._turn(False, time.time()))
        GLib.timeout_add_seconds(10, self.tick)
        self.tick()

    @staticmethod
    def _read():
        try:
            with open(HISTORY) as file:
                history = [{"oldState": int(one["oldState"]), "newState": int(one["newState"]),
                            "wallTimeSecs": int(one["wallTimeSecs"])} for one in json.load(file)]
            if history and history[-1]["newState"]:  # nobody wrote down how that session ended
                history.append({"oldState": 1, "newState": 0,
                                "wallTimeSecs": int(os.stat(HISTORY).st_mtime)})
        except (OSError, ValueError, TypeError, KeyError):
            return []
        times = [one["wallTimeSecs"] for one in history]
        return history if times == sorted(times) else []

    def _turn(self, here, at):
        if here == self.here:
            return
        self.here = here
        if self.history:
            at = max(at, self.history[-1]["wallTimeSecs"])
        self.history.append({"oldState": int(not here), "newState": int(here),
                             "wallTimeSecs": int(at)})
        old = time.time() - KEEP
        while len(self.history) > 1 and self.history[0]["wallTimeSecs"] < old:
            del self.history[0]
        try:
            os.makedirs(os.path.dirname(HISTORY), exist_ok=True)
            with open(HISTORY + ".new", "w", opener=lambda *a: os.open(*a, 0o600)) as file:
                json.dump(self.history, file)
            os.replace(HISTORY + ".new", HISTORY)
        except OSError as error:
            print(f"atrium-session: wellbeing: {error}", flush=True)

    def today(self):
        """Seconds that you were there since three in the morning, as GNOME counts a day."""
        now = time.localtime(time.time() - 3 * 3600)
        start = time.mktime((now.tm_year, now.tm_mon, now.tm_mday, 3, 0, 0, 0, 0, -1))
        total, since = 0, None
        for one in self.history:
            at = max(start, one["wallTimeSecs"])
            if one["newState"]:
                since = at
            elif since is not None:
                total, since = total + at - since, None
        return total + (max(0, time.time() - max(start, since)) if since is not None else 0)

    def tick(self):
        now = time.time()
        if not self.limits.get_boolean("history-enabled"):
            if self.history or self.here:
                self.history, self.here = [], False
                if os.path.exists(HISTORY):
                    os.remove(HISTORY)
        else:
            if abs(now - self.seen) > GONE:  # the PC slept
                self._turn(False, self.seen)
            away = idle.seconds()
            here = away < GONE and not idle.blind and not os.path.exists(LOCKED)
            self._turn(here, now - (0 if here else away))
            if os.path.exists(HISTORY) and now - os.stat(HISTORY).st_mtime > GONE:
                os.utime(HISTORY)  # until now it was as it says
        self.seen = now
        self._limit()
        return True

    def _limit(self):
        on = self.limits.get_boolean("daily-limit-enabled") and bool(self.history)
        left = self.limits.get_uint("daily-limit-seconds") - self.today() if on else WARN + 1
        if left > WARN:
            self.warned = False
        elif left > 0 and not self.warned:
            self.warned = True
            self._say(f"Your screen time for today is over in {span(left)}", "")
        if self.reached != (left <= 0):
            self.reached = left <= 0
            if self.reached:
                self._say("Your screen time for today is over", "Time to stop.")
        grey = self.reached and self.limits.get_boolean("grayscale")
        if grey != self.grey:
            self.grey = grey
            access = settings("org.gnome.desktop.a11y.interface")
            control("filter " + ("grey" if grey else "contrast" if access.get_boolean("high-contrast")
                                 else "off"))

    @staticmethod
    def _say(title, text):
        Notice(title, text, ICON, (("default", ""),),
               lambda _what: subprocess.Popen(["gnome-control-center", "wellbeing"],
                                              stdin=subprocess.DEVNULL),
               {"desktop-entry": GLib.Variant("s", "gnome-wellbeing-panel")})


def start(_quit):
    global kept
    kept = Breaks(), Day()
    own("org.gnome.Shell.ScreenTime")
