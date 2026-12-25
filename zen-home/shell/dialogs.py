"""End the session, the window menu (Alt+Space), and the numbers of the dock (Super+Q)."""
import os

import users
from bus import SYSTEM, properties, session_service, sleep
from common import (SESSION, Gdk, Gio, GLib, Gtk, Panel, app_row, call, control, fill, hear,
                    installed, settings, spawn, windows)
from keys import COMING


END = {
    "logout": ("Log out", "Apps will close.", "panel-primary",
               ["pkill", "-TERM", "-x", "zen-desktop"]),
    "restart": ("Restart", "The computer restarts.", "panel-danger", ["systemctl", "reboot"]),
    "poweroff": ("Shut down", "The computer turns off.", "panel-danger",
                 ["systemctl", "poweroff"]),
}
COUNTDOWN = 60
UPDATED = "/run/reboot-required"  # Ubuntu's sign that an update waits for a restart
SOFTWARE = ("org.gnome.Software", "/org/gnome/Software/OfflineUpdates",
            "org.gnome.Software.OfflineUpdates")  # ones it installs while the PC restarts


class EndSession(Panel):
    """Log out, restart or shut down: asks you and the apps, and does it after a minute, as GNOME
    does; but not by itself while an app has unsaved work. `ask`: the box of the PC's power
    button, with the other choices too."""

    def __init__(self, app, what, run=spawn, ask=False):
        super().__init__(app, END[what][0], 420, cancel=self._cancel)
        self.what, self.run = what, run
        title, text, css, _command = END[what]
        self.label(title, "panel-title")
        self.label(text + (" The latest updates need a restart."
                           if what != "logout" and os.path.exists(UPDATED) else ""))
        self.busy = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=8, visible=False)
        self.box.append(self.busy)
        self.people = self.label("")
        self.people.set_visible(False)
        self.install = Gtk.CheckButton(label="Install the updates that are ready", visible=False,
                                       focus_on_click=False)
        self.box.append(self.install)
        self.objections, self.left = [], COUNTDOWN
        self.count = self.label("")
        others = [("Suspend", "", self._suspend), ("Restart", "", lambda: self.go("restart"))]
        self.cancel, *_, self.button = self.buttons(
            ("Cancel", "", self.close), *(others if ask else ()), (title, css, self.go))
        self.button.grab_focus()
        self.timer = GLib.timeout_add_seconds(1, self._tick)
        self._show()
        session_service("QueryEnd", self._told, what)
        self.ends = [hear(SESSION, "org.gnome.SessionManager", "org.gnome.SessionManager", signal,
                          lambda *_: session_service("Objections", self._told, what))
                     for signal in ("InhibitorAdded", "InhibitorRemoved")]
        if what != "logout":
            users.here(self._others)
            self._software("GetState", self._ready)

    def _told(self, values, _error):
        """Which apps object, and why."""
        objections = values[0] if values else []
        if objections == self.objections:
            return
        self.objections, self.left = objections, COUNTDOWN
        fill(self.busy, [app_row(*objection) for objection in objections])
        self.button.set_label(END[self.what][0] + (" anyway" if objections else ""))
        (self.cancel if objections else self.button).grab_focus()
        self._show()

    def _others(self, names):
        if names:
            self.people.set_label(f"Also logged in: {', '.join(names)}")
            self.people.set_visible(True)

    @staticmethod
    def _software(method, done, *args):
        call(SESSION, *SOFTWARE, method, GLib.Variant("(" + "s" * len(args) + ")", args), done, 3000,
             Gio.DBusCallFlags.NO_AUTO_START)

    def _ready(self, state, _error):
        """Updates to install on the way: yes, unless the battery is too low for that."""
        def battery(now):
            low = now.get("IsPresent") and now["State"] not in (1, 4) and now["Percentage"] < 30
            self.install.set_active(not low)
            if low:
                self.install.set_label("Install the updates that are ready (plug in first)")
            self.install.set_visible(True)
        if state == ("scheduled",):
            properties(SYSTEM, "org.freedesktop.UPower",
                       "/org/freedesktop/UPower/devices/DisplayDevice",
                       "org.freedesktop.UPower.Device", battery)

    def _show(self):
        self.count.set_label(
            "These apps are busy or have unsaved work. Look after them first, or go on anyway."
            if self.objections else
            f"{END[self.what][0]} happens by itself in {self.left} seconds.")

    def _tick(self):
        if not self.objections:
            self.left -= 1
            if self.left <= 0:
                self.timer = 0
                self.go()
                return False
            self._show()
        return True

    def _stop(self):
        if self.timer:
            GLib.source_remove(self.timer)
            self.timer = 0
        while self.ends:
            self.ends.pop()()

    def _cancel(self):
        self._stop()
        session_service("CancelEnd")

    def _suspend(self):
        self.close()
        sleep()

    def go(self, what=None):
        """The apps save their work, then it happens; at once if the session service isn't there."""
        what = what or self.what
        self._stop()
        self.on_cancel = None
        self.close()

        def end(what):
            session_service("End", lambda _values, error: error and self.run(*END[what][3]), what)
        if not self.install.get_visible():
            end(what)
        elif self.install.get_active():  # to shut down it restarts, installs, and is off then
            self._software("SetAction", lambda _values, error: end(what if error else "restart"),
                           "reboot" if what == "restart" else "shutdown")
        else:
            self._software("Cancel", lambda *_: end(what))


class DockNumbers(Panel):
    """Super+Q: which number opens which app of the dock."""

    def __init__(self, app):
        super().__init__(app, "Dock", 260)
        self.box.set_spacing(2)
        self.app = app
        self.label("Super and the number", "panel-text")
        shell = settings("org.gnome.shell")
        there = filter(None, map(installed, shell.get_strv("favorite-apps") if shell else []))
        for number, info in enumerate(list(there)[:10], 1):
            self.item(f"{number % 10}   {info.get_display_name()}", number)

    def item(self, text, number):
        button = Gtk.Button(label=text)
        button.get_child().set_xalign(0)
        button.add_css_class("panel-item")
        button.connect("clicked", lambda *_: self.open(number))
        self.box.append(button)

    def open(self, number):
        self.close()
        self.app.on_app(str(number))

    def _key(self, controller, keyval, code, state):
        if Gdk.KEY_0 <= keyval <= Gdk.KEY_9:
            self.open((keyval - Gdk.KEY_0) or 10)
            return True
        return super()._key(controller, keyval, code, state)


class WindowMenu(Panel):
    """What GNOME's title bar menu does, for the window that has the keyboard."""

    def __init__(self, app, window):
        title = window.get("title") or window.get("app_id") or "Window"
        super().__init__(app, "Window menu", 260)
        self.box.set_spacing(2)
        head = self.label(title)
        head.set_margin_start(12)  # in line with the words of the items
        head.set_margin_end(12)
        head.set_margin_bottom(8)
        head.set_wrap(False)
        head.set_ellipsize(3)
        head.set_max_width_chars(30)
        self.wid = window["id"]
        n = self.wid
        maximized, sticky = window.get("maximized"), window.get("sticky")
        here = window.get("workspace", 1)
        self.item("Take a screenshot", lambda: app.capture.window(n))
        self.item("Minimize", f"minimize {n}")
        self.item("Restore" if maximized else "Maximize", f"maximize {n} {0 if maximized else 1}")
        self.item("Leave full screen" if window.get("fullscreen") else "Full screen (theatre)",
                  f"fullscreen {n} -1")
        self.item("Bring in front of me", f"front {n}")
        # (these three once Zen knows their words)
        if "move-mode" not in COMING:
            self.item("Move with the arrow keys", f"move-mode {n}")
        if "resize-mode" not in COMING:
            self.item("Resize with the arrow keys", f"resize-mode {n}")
        self.separator()
        self.item("Left half", f"snap {n} left")
        self.item("Right half", f"snap {n} right")
        self.snaps(n)
        self.item("Unpin" if window.get("locked") else "Pin in place",
                  f"lock {n} {0 if window.get('locked') else 1}")
        self.separator()
        if "above" not in COMING:
            self.item("Not always on top" if window.get("above") else "Always on top",
                      f"above {n} {0 if window.get('above') else 1}")
        self.item("Only on this workspace" if sticky else "Always on visible workspace",
                  f"sticky {n} {0 if sticky else 1}")
        self.item("Move to previous workspace", f"send {n} prev follow", here > 1 and not sticky)
        self.item("Move to next workspace", f"send {n} next follow", not sticky)
        self.separator()
        self.item("Close", f"close {n}")

    def item(self, text, command, enabled=True, box=None):
        """`command`: a line for Zen, or a function."""
        button = Gtk.Button(label=text, sensitive=enabled)
        button.get_child().set_xalign(0)
        button.add_css_class("panel-item")

        def run(*_):
            self.close()
            # after the menu is gone, so the window has the keyboard again
            GLib.timeout_add(120, lambda: (command() if callable(command)
                                           else control(command)) and False)
        button.connect("clicked", run)
        (box or self.box).append(button)
        return button

    def snaps(self, n):
        """The other halves and the quarters, as little pictures in a row."""
        row = Gtk.Box(homogeneous=True)
        for sign, name, where in (("⬒", "Top half", "top"), ("⬓", "Bottom half", "bottom"),
                                  ("◰", "Top left", "top-left"), ("◳", "Top right", "top-right"),
                                  ("◱", "Bottom left", "bottom-left"),
                                  ("◲", "Bottom right", "bottom-right")):
            button = self.item(sign, f"snap {n} {where}", box=row)
            button.get_child().set_xalign(0.5)
            button.set_tooltip_text(name)
        self.box.append(row)

    def separator(self):
        line = Gtk.Separator()
        line.add_css_class("panel-sep")
        self.box.append(line)


def window_by_id(wid):
    return next((w for w in windows() if w.get("id") == wid), None)
