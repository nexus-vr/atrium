"""Keyboards, mice, touchpads, the pointer and the help for typing and clicking
as Settings has them: Zen hears every change. Apps that want all keys are asked
about. And the keyboard layouts: the one in use, the next or previous one
(Super+Space); zen-layouts.json tells the bar, the on-screen keyboard and
zen-type."""
import fnmatch
import glob
import json
import os

import gi

gi.require_version("GnomeDesktop", "4.0")
from gi.repository import GnomeDesktop  # noqa: E402

from common import (RUNTIME, WINDOWS, Gio, GLib, Panel, bar, control,  # noqa: E402
                    focused_window, spawn, windows)

FILE = os.path.join(RUNTIME, "zen-layouts.json")
TOGETHER = 4  # a keymap holds this many layouts (X11)
TYPING = "org.gnome.desktop.a11y.keyboard"
names = GnomeDesktop.XkbInfo()
followed = []


def follow(words, *schemas):
    """words(settings...) gives the lines for Zen: now, and what is new in them
    whenever a setting changes."""
    every = [Gio.Settings.new(schema) for schema in schemas]
    said = {}

    def tell(*_):
        for i, line in enumerate(words(*every)):
            if said.get(i) != line:
                control(line)
            said[i] = line

    for settings in every:
        settings.connect("changed", tell)
    followed.extend(every)
    tell()


def pointer(interface):
    yield f"pointer {interface['cursor-theme']} {interface['cursor-size']}"


def keyboard(keys):
    yield f"repeat {keys['delay']} {keys['repeat-interval']}" if keys["repeat"] else "repeat 0 0"
    if keys["remember-numlock-state"]:
        yield f"numlock {int(keys['numlock-state'])}"


POINTING = ("speed", "accel-profile", "natural-scroll", "middle-click-emulation")
TAPPING = ("tap-to-click", "tap-button-map", "tap-and-drag", "tap-and-drag-lock", "click-method",
           "disable-while-typing", "send-events")


def devices(mouse, touchpad):
    def line(kind, key, value):
        return f"device {kind} {key} {int(value) if isinstance(value, bool) else value}"

    for key in (*POINTING, "left-handed"):
        yield line("mouse", key, mouse[key])
    for key in POINTING + TAPPING:
        yield line("touchpad", key, touchpad[key])
    left = touchpad["left-handed"]
    yield line("touchpad", "left-handed", mouse["left-handed"] if left == "mouse" else left == "left")
    yield line("touchpad", "scroll-method", "two-finger" if touchpad["two-finger-scrolling-enabled"]
               else "edge" if touchpad["edge-scrolling-enabled"] else "none")


def access_keys(keys):
    def flags(*names):
        return " ".join(str(int(keys[name])) for name in names)

    yield "keys sticky " + flags("stickykeys-enable", "stickykeys-two-key-off", "stickykeys-modifier-beep")
    yield (f"keys slow {keys['slowkeys-delay'] if keys['slowkeys-enable'] else 0} "
           + flags("slowkeys-beep-press", "slowkeys-beep-accept", "slowkeys-beep-reject"))
    yield (f"keys bounce {keys['bouncekeys-delay'] if keys['bouncekeys-enable'] else 0} "
           + flags("bouncekeys-beep-reject"))
    # GNOME's 10 ("pixels a second") would take a minute from one window to the next
    yield (f"keys mouse {50 * keys['mousekeys-max-speed'] if keys['mousekeys-enable'] else 0} "
           f"{keys['mousekeys-accel-time']} {keys['mousekeys-init-delay']}")
    yield "keys shift " + flags("enable")


def clicking(mouse):
    still = round(1000 * mouse["dwell-time"]) if mouse["dwell-click-enabled"] else 0
    held = round(1000 * mouse["secondary-click-time"]) if mouse["secondary-click-enabled"] else 0
    yield f"dwell {still} {mouse['dwell-threshold']} {held}"


def remember_num_lock(on):
    keys = Gio.Settings.new("org.gnome.desktop.peripherals.keyboard")
    if keys["remember-numlock-state"]:
        keys["numlock-state"] = on == "1"


HELP = {  # switched on or off with Shift: the setting, its name, and what you did
    "sticky": ("stickykeys-enable", "Sticky Keys", "You just pressed the Shift key 5 times in a row."),
    "slow": ("slowkeys-enable", "Slow Keys", "You just held down the Shift key for 8 seconds."),
}


told = None  # the box that says so


def switch_help(which):
    global told
    setting, name, did = HELP[which]
    keys = Gio.Settings.new(TYPING)
    on = not keys[setting]
    if which == "sticky" and not on and keys["stickykeys-two-key-off"]:
        did = "You just pressed two keys at once, or pressed the Shift key 5 times in a row."
    keys[setting] = on
    if told:
        told.close()
    told = help_box(keys, setting, name, did, on)
    told.present()


def help_box(keys, setting, name, did, on):
    panel = Panel(shell, name, 460)
    panel.label(f"{name} turned {'on' if on else 'off'}", "panel-title")
    does = "This is the shortcut for" if on else "This turns off"
    panel.label(f"{did} {does} the {name} feature, which affects the way your keyboard works.")

    def back():
        keys[setting] = not on
        panel.close()
    panel.buttons((f"Turn {'off' if on else 'on'}", "", back),
                  (f"Leave {'on' if on else 'off'}", "panel-primary", panel.close))
    return panel


# --- apps that want all keys -------------------------------------------------------

# the answers, where GNOME keeps them (Settings > Apps shows them)
STORE = ("org.freedesktop.impl.portal.PermissionStore", "/org/freedesktop/impl/portal/PermissionStore",
         "org.freedesktop.impl.portal.PermissionStore")
ANSWERS = ("gnome", "shortcuts-inhibitor")
# X11 programs do it for every menu: only these may ask, and those in the setting. The last one
# says so by itself, which Zen doesn't hear.
X11_MAY_ASK = ["gnome-boxes", "remote-viewer", "virt-viewer", "virt-manager", "vinagre", "vncviewer",
               "Xephyr", "xfreerdp"]
asking = {}  # window: its box
answers = {}  # (window, app_id): allowed; X11 programs ask again with every click


def store(method, parameters, reply=None):
    return Gio.bus_get_sync(Gio.BusType.SESSION, None).call_sync(
        *STORE, method, parameters, reply and GLib.VariantType(reply), Gio.DBusCallFlags.NONE, 3000, None)


def app_of(window):
    app_id = window["app_id"] or ""
    for name in (app_id, app_id.lower()):
        try:
            return Gio.DesktopAppInfo.new(name + ".desktop")
        except TypeError:  # there is none
            pass
    return next((app for app in Gio.AppInfo.get_all()
                 if app_id and (app.get_startup_wm_class() or "").lower() == app_id.lower()), None)


def may_ask(window):
    rules = X11_MAY_ASK + list(Gio.Settings.new("org.gnome.mutter.wayland")["xwayland-grab-access-rules"])
    fits = [rule for rule in rules
            if fnmatch.fnmatchcase((window["app_id"] or "").lower(), rule.lstrip("!").lower())]
    return bool(fits) and not any(rule[0] == "!" for rule in fits)


def all_keys(what, tries=5):
    wanted, _, x11 = what.partition(" ")
    window = next((w for w in windows() if w["id"] == int(wanted)), None)
    if not window and tries:  # it has just opened, the list comes in a moment
        GLib.timeout_add(100, all_keys, what, tries - 1)
    if not window or wanted in asking or (x11 and not may_ask(window)):
        return
    app = app_of(window)
    answer = app and app.get_id()
    before = answers.get((wanted, window["app_id"]))
    if before is not None or answer == "org.gnome.Settings.desktop" \
            or window["app_id"] == "dev.atrium.OtherComputer":
        # Settings tries out a new shortcut; about another computer (portal/input_capture.py) you
        # have been asked
        control(f"all-keys {wanted} {int(before is not False)}")
        return
    try:
        known = store("Lookup", GLib.Variant("(ss)", ANSWERS), "(a{sas}v)").unpack()[0]
    except GLib.Error:  # nobody has been asked about yet
        known = {}
    if known.get(answer):
        control(f"all-keys {wanted} {int(known[answer] == ['GRANTED'])}")
        return
    asking[wanted] = ask_all_keys(window, answer, app.get_name() if app else window["title"])
    asking[wanted].present()


def ask_all_keys(window, app_id, name):
    def say(allow):
        control(f"all-keys {window['id']} {int(allow)}")
        answers[str(window["id"]), window["app_id"]] = allow
        if app_id:
            store("SetPermission", GLib.Variant(
                "(sbssas)", (ANSWERS[0], True, ANSWERS[1], app_id, ["GRANTED" if allow else "DENIED"])))
        panel.close()

    panel = Panel(shell, "All keys", 460, cancel=lambda: asking.pop(str(window["id"])))
    panel.label(f"Let {name} have all keys?", "panel-title")
    panel.label("It would get the desktop's shortcuts, too, while its window has the keyboard. "
                "Super+Escape gives them back to you.")
    panel.buttons(("Deny", "", lambda: say(False)), ("Allow", "panel-primary", lambda: say(True)))
    return panel


# --- layouts --------------------------------------------------------------------


def describe(there):
    """[{id, name, short}]; two of the same language are en₁ and en₂."""
    found = []
    for kind, name in there:
        if kind == "ibus":
            engine = methods.engines[name]
            found.append({"id": methods.layout(name), "name": engine.get_longname(),
                          "short": engine.get_symbol() or engine.get_language()[:2]})
            continue
        known, title, short, _layout, _variant = names.get_layout_info(name)
        found.append({"id": name, "name": title if known else name,
                      "short": short if known else name.partition("+")[0]})
    shorts = [layout["short"] for layout in found]
    for i, short in enumerate(shorts):
        if shorts.count(short) > 1:
            found[i]["short"] += chr(ord("₁") + shorts[:i].count(short))
    return found


class Methods:
    """IBus, for Chinese, Japanese and more: it works with Zen's text boxes by
    itself, here it is started and told which of its engines is chosen. Only
    once there is one: it comes with none (ibus-libpinyin and others have them)."""
    def __init__(self):
        self.engines, self.bus = {}, None
        folders = os.environ.get("IBUS_COMPONENT_PATH", "/usr/share/ibus/component").split(":")
        if not ({os.path.basename(file) for folder in folders for file in glob.glob(folder + "/*.xml")}
                - {"dconf.xml", "gtkextension.xml", "gtkpanel.xml", "memconf.xml", "simple.xml", "table.xml"}
                or glob.glob("/usr/share/ibus-table/tables/*.db")):
            return
        try:
            gi.require_version("IBus", "1.0")
            from gi.repository import IBus
        except (ImportError, ValueError):
            return
        spawn("/usr/libexec/ibus-ui-gtk3", "--enable-wayland-im", "--exec-daemon",
              "--daemon-args", "--xim --panel disable")
        self.bus = IBus.Bus.new_async()
        self.bus.connect("connected", lambda bus: bus.list_engines_async(-1, None, self.listed))

    def listed(self, bus, result):
        self.engines = {engine.get_name(): engine for engine in bus.list_engines_async_finish(result)}
        layouts.changed()

    def layout(self, name):
        """The one its keys come from."""
        engine = self.engines[name]
        layout, variant = engine.get_layout(), engine.get_layout_variant()
        return ("us" if layout in ("", "default") else layout) + (f"+{variant}" if variant else "")

    def use(self, name):
        """None: a plain layout, the keys go straight to the app."""
        if name:
            self.bus.set_global_engine_async(name, -1, None, None)
        control(f"input-method {int(bool(name))}")


class Layouts:
    def __init__(self):
        self.settings = Gio.Settings.new("org.gnome.desktop.input-sources")
        self.settings.connect("changed", self.changed)
        self.there, self.current = [], 0
        self.windows, self.window, self.monitor = {}, None, None
        self.changed()

    def changed(self, *_):
        """The list, or an option, in Settings."""
        was = self.there[self.current] if self.there else None
        self.there = [(kind, name) for kind, name in self.settings["sources"]
                      if kind == "xkb" or name in methods.engines] or [("xkb", "us")]
        self.windows = {}  # which one each window has
        self.window = (focused_window() or {}).get("id")
        self.use(self.there.index(was) if was in self.there else 0, tell=False)
        if not self.settings["per-window"]:
            self.monitor = None
        elif self.monitor is None:
            self.monitor = Gio.File.new_for_path(WINDOWS).monitor_file(
                Gio.FileMonitorFlags.WATCH_MOVES, None)
            self.monitor.connect("changed", self.focus)

    def use(self, which, tell=True):
        self.current = which % len(self.there)
        first = self.current - self.current % TOGETHER
        some = [(methods.layout(name) if kind == "ibus" else name).partition("+")
                for kind, name in self.there[first:first + TOGETHER]]
        layouts = ",".join(name for name, _, _variant in some)
        variants = ",".join(variant for _name, _, variant in some)
        options = ",".join(self.settings["xkb-options"])
        control(f"keymap {layouts} {variants or '-'} {options or '-'} {self.current - first}")
        kind, name = self.there[self.current]
        methods.use(name if kind == "ibus" else None)
        described = describe(self.there)
        with open(FILE + ".tmp", "w") as file:
            json.dump({"layouts": described, "current": self.current,
                       "xkb": f"{layouts}|{variants}|{self.current - first}"}, file)
        os.replace(FILE + ".tmp", FILE)
        self.windows[self.window] = self.current
        if tell:
            bar("osd", json.dumps({"icon": "input-keyboard-symbolic",
                                   "text": described[self.current]["name"]}))

    def switch(self, step):
        if len(self.there) > 1:
            self.use(self.current + step)

    def focus(self, *_):
        """With one layout for each window: another window has the keyboard."""
        window = (focused_window() or {}).get("id")
        if window in (None, self.window):
            return
        self.window = window
        if self.windows.get(window, 0) != self.current:
            self.use(self.windows.get(window, 0), tell=False)

    def of_zen(self, group):
        """A key switched it (an option such as grp:alt_shift_toggle)."""
        first = self.current - self.current % TOGETHER
        self.use(first + int(group) if first + int(group) < len(self.there) else first)


methods = layouts = None


def start(desktop_service):
    global shell, methods, layouts
    shell = desktop_service
    methods = Methods()
    layouts = Layouts()
    follow(pointer, "org.gnome.desktop.interface")
    follow(keyboard, "org.gnome.desktop.peripherals.keyboard")
    follow(devices, "org.gnome.desktop.peripherals.mouse", "org.gnome.desktop.peripherals.touchpad")
    follow(access_keys, TYPING)
    follow(clicking, "org.gnome.desktop.a11y.mouse")


WORDS = {"input-next": lambda: layouts.switch(1), "input-prev": lambda: layouts.switch(-1),
         "input-layout": lambda which: layouts.use(int(which)),
         "input-group": lambda group: layouts.of_zen(group), "num-lock": remember_num_lock,
         "a11y-keys": switch_help, "all-keys": all_keys}
