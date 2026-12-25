"""What the lock panel has beside the password field: what arrived, the music, volume, brightness,
text size, the keyboard layout, other users, sleep and shutting down.

zen-lock works without this, and leaves it out after a panel that died. Nothing here may hold it up
or open the lock."""
import json
import os
import re
import sys
import time

from gi.repository import Gdk, Gio, GLib, Gtk

sys.path.insert(1, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                                "session"))
import users  # noqa: E402
from bus import (LOGIND, RUNTIME, SESSION, SYSTEM, call, forbidden, hear,  # noqa: E402
                 reason, session_service, settings)

LAYOUTS = os.path.join(RUNTIME, "zen-layouts.json")
NOTIFICATIONS = os.path.join(RUNTIME, "zen-notifications.json")
SHORTCUTS = os.path.join(RUNTIME, "zen-shortcuts")
# the desktop service's words that shortcuts may still say while locked
WORDS = {"volume-up", "volume-down", "volume-up-fine", "volume-down-fine", "mute", "mic-mute",
         "brightness-up", "brightness-down", "brightness-cycle", "input-next", "input-prev",
         "keyboard-light:up", "keyboard-light:down", "keyboard-light:toggle", "suspend", "hibernate",
         "airplane", "touchpad:on", "touchpad:off", "touchpad:toggle", "media-play", "media-pause",
         "media-stop", "media-next", "media-previous", "media-forward", "media-rewind",
         "screenreader", "magnifier", "screen-keyboard", "contrast", "text-size:up",
         "text-size:down"}
LARGE = 1.25  # GNOME's "Large Text"
PLAYER, PLAYER_PATH = "org.mpris.MediaPlayer2.Player", "/org/mpris/MediaPlayer2"


def say(word):
    """A word for the desktop service, as a shortcut says it."""
    try:
        fd = os.open(os.path.join(RUNTIME, "zen-shell.fifo"), os.O_WRONLY | os.O_NONBLOCK)
    except OSError:  # it isn't there
        return
    try:
        os.write(fd, (word + "\n").encode())
    finally:
        os.close(fd)


def read(path):
    try:
        with open(path) as file:
            return json.load(file)
    except (OSError, ValueError):
        return None


def empty(box):
    while box.get_first_child():
        box.remove(box.get_first_child())


def label(text, css):
    made = Gtk.Label(label=text, xalign=0, hexpand=True, ellipsize=3)
    made.add_css_class(css)
    return made


class Extras:
    def __init__(self, window):
        self.window = window
        self.interface = settings("org.gnome.desktop.interface", self._setting)
        self.notes = settings("org.gnome.desktop.notifications", lambda _key: self._notes())
        self.since, self.seen, self.layouts = time.time(), {}, None
        self._messages()
        self.music = Music(window.news)
        self.news = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
        window.news.append(self.news)
        self._keyboard()
        self._tools()
        self._power()
        window.entry.set_show_peek_icon(not forbidden("show-password"))
        self._setting("clock-format")
        self._setting("font-name")
        self.tick()
        GLib.timeout_add_seconds(1, self.tick)

    def button(self, box, icon, name, pressed):
        made = Gtk.Button(icon_name=icon, tooltip_text=name)
        made.add_css_class("lock-tool")
        made.set_focus_on_click(False)
        made.connect("clicked", lambda _b: pressed())
        box.append(made)
        return made

    # --- the line under the password field --------------------------------------------

    def _messages(self):
        """What the bar shows otherwise: volume 40% ..."""
        box = Gtk.Box(spacing=10, halign=Gtk.Align.CENTER)
        self.icon, self.text = Gtk.Image(), Gtk.Label()
        self.level = Gtk.ProgressBar(valign=Gtk.Align.CENTER, width_request=150)
        self.text.add_css_class("lock-status")
        for part in (self.icon, self.level, self.text):
            box.append(part)
        self.window.messages.add_named(box, "osd")
        self.timer = 0
        action = Gio.SimpleAction.new("osd", GLib.VariantType("s"))
        action.connect("activate", lambda _a, value: self.osd(value.get_string()))
        self.window.get_application().add_action(action)

    def osd(self, given):
        there = json.loads(given)
        self.icon.set_from_icon_name(there.get("icon"))
        self.text.set_label(there.get("text") or "")
        self.level.set_visible(there.get("level") is not None)
        self.level.set_fraction(min((there.get("level") or 0) / 100, 1))
        self.window.messages.set_visible_child_name("osd")
        if self.timer:
            GLib.source_remove(self.timer)

        def over():
            self.timer = 0
            self.window.messages.set_visible_child(self.window.status)
            return False
        self.timer = GLib.timeout_add(2500, over)

    # --- the keyboard ------------------------------------------------------------------

    def _keyboard(self):
        self.layout = Gtk.Button(visible=False)
        self.layout.add_css_class("lock-tool")
        self.layout.set_focus_on_click(False)
        self.layout.connect("clicked", lambda _b: say("input-next"))
        self.window.beside.append(self.layout)
        self.caps = Gtk.Label(label="Caps Lock is on", visible=False)
        self.caps.add_css_class("lock-warning")
        self.window.below.append(self.caps)
        seat = Gdk.Display.get_default().get_default_seat()
        self.keyboard = seat and seat.get_keyboard()
        if self.keyboard:
            self.keyboard.connect("notify::caps-lock-state", self._caps)
            self._caps()
        # Zen's shortcuts rest while it is locked, so their keys come here
        self.held = None
        keys = Gtk.EventControllerKey(propagation_phase=Gtk.PropagationPhase.CAPTURE)
        keys.connect("key-pressed", self._key)
        keys.connect("key-released", lambda *_: setattr(self, "held", None))
        self.window.add_controller(keys)

    def _caps(self, *_):
        self.caps.set_visible(self.keyboard.get_caps_lock_state())

    def _key(self, _controller, keyval, code, state):
        if keyval == Gdk.KEY_PowerOff:
            action = settings("org.gnome.settings-daemon.plugins.power")
            if action and action.get_string("power-button-action") != "interactive":
                say("power")
            else:
                self.power.set_visible(True)
            return True
        modifiers = sum(bit for mask, bit in ((Gdk.ModifierType.SHIFT_MASK, 1),
                                              (Gdk.ModifierType.CONTROL_MASK, 4),
                                              (Gdk.ModifierType.ALT_MASK, 8),
                                              (Gdk.ModifierType.SUPER_MASK, 64)) if state & mask)
        repeats, word = self._shortcut(modifiers, Gdk.keyval_to_lower(keyval))
        if word is None:
            return False
        if repeats or self.held != code:
            say(word)
        self.held = code
        return True

    @staticmethod
    def _shortcut(modifiers, keyval):
        try:
            with open(SHORTCUTS) as file:
                for line in file:
                    parts = line.rstrip("\n").split(" ", 3)
                    if len(parts) == 4 and parts[1:3] == [str(modifiers), str(keyval)] \
                            and parts[3][0] == "!" and parts[3][1:] in WORDS:
                        return parts[0] != "0", parts[3][1:]
        except OSError:
            pass
        return False, None

    # --- the row of buttons ----------------------------------------------------------------

    def _tools(self):
        self.tools = Gtk.Box(spacing=6, halign=Gtk.Align.CENTER)
        self.tools.add_css_class("lock-tools")
        self.window.below.append(self.tools)
        for icon, name, word in (
                ("audio-volume-muted-symbolic", "Sound off or on", "mute"),
                ("audio-volume-low-symbolic", "Quieter", "volume-down"),
                ("audio-volume-high-symbolic", "Louder", "volume-up"),
                ("weather-clear-night-symbolic", "Darker", "brightness-down"),
                ("display-brightness-symbolic", "Brighter", "brightness-up")):
            self.button(self.tools, icon, name, lambda w=word: say(w))
        if self.interface:
            self.button(self.tools, "preferences-desktop-font-symbolic", "Large text", self._large)
        self.others = self.button(self.tools, "system-users-symbolic", "Switch user", self._switch)
        self.others.set_visible(False)
        users.others(self.others.set_visible)
        self.button(self.tools, "system-shutdown-symbolic", "Sleep or shut down",
                    lambda: self.power.set_visible(not self.power.get_visible()))

    def _large(self):
        now = self.interface.get_double("text-scaling-factor")
        self.interface.set_double("text-scaling-factor", 1.0 if now > 1 else LARGE)

    def _switch(self):
        users.switch(lambda why: self.window.set_status(f"Couldn't switch: {why}", error=True))

    # --- sleep and shutting down -------------------------------------------------------------

    def _power(self):
        """The button on the PC opens it, too."""
        self.power = Gtk.Box(spacing=6, halign=Gtk.Align.CENTER, visible=False)
        self.power.add_css_class("lock-tools")
        self.window.below.append(self.power)
        for name, method, what in (("Suspend", "Suspend", None), ("Restart", "Reboot", "restart"),
                                   ("Shut down", "PowerOff", "poweroff")):
            made = Gtk.Button(label=name)
            made.add_css_class("lock-end")
            made.set_focus_on_click(False)
            made.connect("clicked", self._end, name, method, what)
            made.set_visible(not what or not forbidden("log-out"))
            self.power.append(made)

    def _end(self, button, name, method, what):
        """Only sleep is harmless: the others want a second press, and tell the apps before."""
        def logind(_values=None, error=True):
            if error:  # there is no session service: at once, then
                call(SYSTEM, *LOGIND, method, GLib.Variant("(b)", (False,)), lambda _values, error:
                     error and self.window.set_status(reason(error), error=True))

        def objections(values, _error):
            if values and values[0]:
                names = ", ".join(dict.fromkeys(app for app, _icon, _why in values[0]))
                self.window.set_status(f"Busy or not saved: {names}", error=True)

        def later():
            if button.get_label() != name:
                button.set_label(name)
                session_service("CancelEnd")
            return False
        if what and button.get_label() == name:
            button.set_label(f"{name} now?")
            session_service("QueryEnd", objections, what)
            GLib.timeout_add_seconds(5, later)
            return
        button.set_label(name)
        self.power.set_visible(False)
        if what:
            session_service("End", logind, what)
        else:
            logind()

    # --- what changes ----------------------------------------------------------------------------

    def _setting(self, key):
        if key == "clock-format":
            twelve = self.interface and self.interface.get_string(key) == "12h"
            self.window.clock = "%-I:%M %p" if twelve else "%H:%M"
            self.window.tick()
        elif self.interface and key in ("font-name", "text-scaling-factor"):
            # (other programs have it from the portal, see zen-lock)
            gtk = Gtk.Settings.get_default()
            gtk.set_property("gtk-font-name", self.interface.get_string("font-name"))
            gtk.set_property("gtk-xft-dpi", round(
                96 * 1024 * self.interface.get_double("text-scaling-factor")))

    def tick(self):
        for path, changed in ((NOTIFICATIONS, self._notes), (LAYOUTS, self._layout)):
            try:
                stamp = os.stat(path).st_mtime_ns
            except OSError:
                stamp = None
            if stamp != self.seen.get(path):
                self.seen[path] = stamp
                changed()
        return True

    def _layout(self):
        there = read(LAYOUTS) or {"layouts": []}
        self.layout.set_visible(len(there["layouts"]) > 1)
        if len(there["layouts"]) > 1:
            now = there["layouts"][there["current"]]
            self.layout.set_label(now["short"])
            self.layout.set_tooltip_text(now["name"])

    def _own(self, note):
        """What Settings > Notifications says about its app: (shown here, with its text)."""
        name = re.sub("--+", "-", re.sub("[^a-z0-9-]", "-", (note.get("desktop") or "").lower()))
        if not name or name not in self.notes.get_strv("application-children"):
            return True, False
        own = Gio.Settings.new_with_path(
            "org.gnome.desktop.notifications.application",
            f"/org/gnome/desktop/notifications/application/{name}/")
        return own.get_boolean("show-in-lock-screen"), own.get_boolean("details-in-lock-screen")

    def _notes(self):
        """What arrived while locked: which apps and how many. The text only for apps that may
        (anyone near the headset can read the panel)."""
        empty(self.news)
        if not self.notes or not self.notes.get_boolean("show-in-lock-screen"):
            return
        apps = {}  # app -> [how many, the newest one's text if it may be shown]
        for note in read(NOTIFICATIONS) or []:
            shown, details = self._own(note)
            if note.get("ts", 0) >= self.since and shown and not note.get("transient"):
                app = (note.get("app") or "").strip() or "Notification"
                many, _text = apps.pop(app, (0, ""))
                apps[app] = (many + 1, " · ".join(filter(None, (
                    note.get("summary"), note.get("body")))) if details else "")
        newest = list(reversed(apps.items()))
        for app, (many, text) in newest[:4]:
            box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=2)
            box.add_css_class("lock-note")
            row = Gtk.Box(spacing=8)
            row.append(Gtk.Image(icon_name="preferences-system-notifications-symbolic"))
            row.append(label(app[:1].upper() + app[1:], "lock-note-app"))
            count = label(f"{many} new" if many > 1 else "new", "lock-note-count")
            count.set_hexpand(False)
            row.append(count)
            box.append(row)
            if text:
                box.append(label(" ".join(text.split()), "lock-note-count"))
            self.news.append(box)
        if len(newest) > 4:
            self.news.append(label(f"and {len(newest) - 4} more apps", "lock-note-count"))


class Music:
    """The player that plays, or the one that did: its title and three buttons."""

    def __init__(self, box):
        self.players = {}  # name -> its properties
        self.row = Gtk.Box(spacing=6, visible=False)
        self.row.add_css_class("lock-note")
        words = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, hexpand=True,
                        valign=Gtk.Align.CENTER)
        self.title, self.artist = label("", "lock-note-app"), label("", "lock-note-count")
        words.append(self.title)
        words.append(self.artist)
        self.row.append(words)
        self.buttons = {}
        for icon, name, method in (("media-skip-backward-symbolic", "Previous", "Previous"),
                                   ("media-playback-pause-symbolic", "Play or pause", "PlayPause"),
                                   ("media-skip-forward-symbolic", "Next", "Next")):
            button = Gtk.Button(icon_name=icon, tooltip_text=name)
            button.add_css_class("lock-tool")
            button.set_focus_on_click(False)
            button.connect("clicked", lambda _b, m=method: call(
                SESSION, self.now, PLAYER_PATH, PLAYER, m, flags=Gio.DBusCallFlags.NO_AUTO_START))
            self.row.append(button)
            self.buttons[method] = button
        box.append(self.row)
        self.now = None
        hear(SESSION, "org.freedesktop.DBus", "org.freedesktop.DBus", "NameOwnerChanged",
             lambda _path, values: self._owner(values[0], values[2]))
        hear(SESSION, None, "org.freedesktop.DBus.Properties", "PropertiesChanged",
             lambda _path, _values: self.look(), PLAYER_PATH, PLAYER)
        call(SESSION, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
             "ListNames", done=lambda values, _error: [self._owner(name, True)
                                                       for name in (values or [[]])[0]])

    def _owner(self, name, there):
        if name.startswith("org.mpris.MediaPlayer2."):
            self.players.pop(name, None)
            if there:
                self.players[name] = {}
            self.look()

    def look(self):
        for name in list(self.players):
            call(SESSION, name, PLAYER_PATH, "org.freedesktop.DBus.Properties", "GetAll",
                 GLib.Variant("(s)", (PLAYER,)), lambda values, _e, n=name: self._know(n, values))
        self._show()

    def _know(self, name, values):
        if name in self.players:
            self.players[name] = values[0] if values else {}
            self._show()

    def _show(self):
        order = {"Playing": 2, "Paused": 1}
        self.now = max(self.players, default=None,
                       key=lambda n: order.get(self.players[n].get("PlaybackStatus"), 0))
        there = self.players.get(self.now) or {}
        self.row.set_visible(there.get("PlaybackStatus") in order)
        about = there.get("Metadata") or {}
        self.title.set_label(str(about.get("xesam:title") or "Music"))
        artist = about.get("xesam:artist") or []
        self.artist.set_label(", ".join(artist) if isinstance(artist, list) else str(artist))
        self.artist.set_visible(bool(artist))
        self.buttons["PlayPause"].set_icon_name(
            "media-playback-pause-symbolic" if there.get("PlaybackStatus") == "Playing"
            else "media-playback-start-symbolic")
        self.buttons["Previous"].set_sensitive(there.get("CanGoPrevious", False))
        self.buttons["Next"].set_sensitive(there.get("CanGoNext", False))
