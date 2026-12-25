"""GNOME's keyboard shortcuts, for Zen.

Reads the same settings GNOME uses (Settings > Keyboard, custom shortcuts
too) and writes $XDG_RUNTIME_DIR/zen-shortcuts, which Zen's shortcut table
reads (zen/zns/include/zns/shortcuts.h). A command is either a line for Zen's
control pipe or !WORD, which comes back to zen-shell.
"""
import ctypes
import os

import gi

gi.require_version("Gdk", "4.0")
gi.require_version("Gtk", "4.0")
from gi.repository import Gdk, Gio, Gtk  # noqa: E402

RUNTIME = os.environ.get("XDG_RUNTIME_DIR", f"/run/user/{os.getuid()}")
PATH = os.path.join(RUNTIME, "zen-shortcuts")

WM = "org.gnome.desktop.wm.keybindings"
SHELL = "org.gnome.shell.keybindings"
MEDIA = "org.gnome.settings-daemon.plugins.media-keys"
TILING = "org.gnome.shell.extensions.tiling-assistant"
MUTTER = "org.gnome.mutter.keybindings"
DOCK = "org.gnome.shell.extensions.dash-to-dock"
CUSTOM = MEDIA + ".custom-keybinding"

REPEATS = {"!volume-up", "!volume-down", "!volume-up-fine", "!volume-down-fine",
           "!brightness-up", "!brightness-down", "!keyboard-light:up", "!keyboard-light:down"}

# setting -> what Zen does
ACTIONS = {
    WM: {
        "close": "close focused",
        "minimize": "minimize focused",
        "toggle-maximized": "maximize focused -1",
        "maximize": "maximize focused",
        "unmaximize": "snap focused none",
        "toggle-fullscreen": "fullscreen focused -1",
        "toggle-on-all-workspaces": "sticky focused -1",
        "activate-window-menu": "!window-menu",
        "panel-run-dialog": "!run",
        "cycle-windows": "cycle windows",
        "cycle-windows-backward": "cycle windows back",
        "cycle-group": "cycle group",
        "cycle-group-backward": "cycle group back",
        "switch-group": "cycle group",
        "switch-group-backward": "cycle group back",
        "switch-to-workspace-left": "workspace prev",
        "switch-to-workspace-up": "workspace prev",
        "switch-to-workspace-right": "workspace next",
        "switch-to-workspace-down": "workspace next",
        "switch-to-workspace-last": "workspace last",
        "move-to-workspace-left": "send focused prev follow",
        "move-to-workspace-up": "send focused prev follow",
        "move-to-workspace-right": "send focused next follow",
        "move-to-workspace-down": "send focused next follow",
        "move-to-workspace-last": "send focused last follow",
        "switch-input-source": "!input-next",
        "switch-input-source-backward": "!input-prev",
        "show-desktop": "!show-desktop",
        "begin-move": "move-mode focused",
        "begin-resize": "resize-mode focused",
        "always-on-top": "above focused -1",
        "toggle-above": "above focused -1",
        "raise": "raise focused",
        "lower": "lower focused",
        **{f"switch-to-workspace-{n}": f"workspace {n}" for n in range(1, 13)},
        **{f"move-to-workspace-{n}": f"send focused {n} follow" for n in range(1, 13)},
    },
    SHELL: {
        "toggle-overview": "overview toggle",
        "toggle-application-view": "!apps",
        "toggle-message-tray": "!notifications",
        "toggle-quick-settings": "!quick-settings",
        "focus-active-notification": "!notification",
        "show-screenshot-ui": "!screenshot-ui",
        "screenshot": "!screenshot",
        "screenshot-window": "!screenshot-window",
        "show-screen-recording-ui": "!record",
        "screen-brightness-up": "!brightness-up",
        "screen-brightness-down": "!brightness-down",
        "screen-brightness-cycle": "!brightness-cycle",
        # (the headset is the only screen)
        "screen-brightness-up-monitor": "!brightness-up",
        "screen-brightness-down-monitor": "!brightness-down",
        "screen-brightness-cycle-monitor": "!brightness-cycle",
        "shift-overview-up": "!overview-up", "shift-overview-down": "!overview-down",
        **{f"switch-to-application-{n}": f"!app:{n}" for n in range(1, 10)},
        **{f"open-new-window-application-{n}": f"!app-new:{n}" for n in range(1, 10)},
    },
    DOCK: {
        **{f"app-hotkey-{n}": f"!app:{n}" for n in range(1, 11)},
        **{f"app-ctrl-hotkey-{n}": f"!app-new:{n}" for n in range(1, 11)},
        **{f"app-shift-hotkey-{n}": f"!app-new:{n}" for n in range(1, 11)},
        "shortcut": "!dock",
    },
    MUTTER: {
        "toggle-tiled-left": "snap focused left",
        "toggle-tiled-right": "snap focused right",
        "switch-monitor": "!display",
    },
    TILING: {
        "restore-window": "snap focused none",
        "tile-maximize": "maximize focused",
        "tile-left-half": "snap focused left",
        "tile-right-half": "snap focused right",
        "tile-top-half": "snap focused top",
        "tile-bottom-half": "snap focused bottom",
        "tile-topleft-quarter": "snap focused top-left",
        "tile-topright-quarter": "snap focused top-right",
        "tile-bottomleft-quarter": "snap focused bottom-left",
        "tile-bottomright-quarter": "snap focused bottom-right",
    },
    MEDIA: {
        "volume-up": "!volume-up", "volume-down": "!volume-down",
        "volume-up-precise": "!volume-up-fine", "volume-down-precise": "!volume-down-fine",
        "volume-up-quiet": "!volume-up", "volume-down-quiet": "!volume-down",
        "volume-mute": "!mute", "volume-mute-quiet": "!mute", "mic-mute": "!mic-mute",
        "play": "!media-play", "pause": "!media-pause", "stop": "!media-stop",
        "next": "!media-next", "previous": "!media-previous",
        "playback-forward": "!media-forward", "playback-rewind": "!media-rewind",
        "playback-random": "!media-shuffle", "playback-repeat": "!media-repeat",
        "media": "!media-player",
        "terminal": "!terminal", "www": "!www", "email": "!email", "home": "!files",
        "calculator": "!calculator", "control-center": "!settings", "help": "!help",
        "search": "!apps", "logout": "!logout", "power": "!power",
        "shutdown": "!poweroff", "reboot": "!restart",
        "screensaver": "screen-lock", "suspend": "!suspend", "hibernate": "!hibernate",
        "screenreader": "!screenreader", "rfkill": "!airplane", "eject": "!eject",
        "rfkill-bluetooth": "!bluetooth", "battery-status": "!battery",
        "keyboard-brightness-up": "!keyboard-light:up",
        "keyboard-brightness-down": "!keyboard-light:down",
        "keyboard-brightness-toggle": "!keyboard-light:toggle",
        "touchpad-on": "!touchpad:on", "touchpad-off": "!touchpad:off",
        "touchpad-toggle": "!touchpad:toggle",
        "magnifier": "!magnifier", "on-screen-keyboard": "!screen-keyboard",
        "toggle-contrast": "!contrast", "increase-text-size": "!text-size:up",
        "decrease-text-size": "!text-size:down",
        # Ubuntu's screen magnifier: in space the window itself gets bigger
        "magnifier-zoom-in": "zoom focused 1.2", "magnifier-zoom-out": "zoom focused 0.8333",
    },
}

# Zen doesn't know these words yet: until then their keys go to the apps, as
# before (whoever builds a word takes it out here)
COMING = set()

# Atrium's own (built into Zen): voice typing, theatre, the grid, emoji and the
# window switcher keep their keys. GNOME's Super+H (minimize) moves aside.
RESERVED = {("t", 64), ("f", 64), ("h", 64), ("period", 64), ("semicolon", 64),
            ("Tab", 8), ("Tab", 9), ("Tab", 64)}
MOVED = {("h", 64): ("h", 64 | 1)}

# on the key itself (unshifted, Num Lock aside) the keypad's digits are these
KEYPAD = {"KP_0": "KP_Insert", "KP_1": "KP_End", "KP_2": "KP_Down", "KP_3": "KP_Next",
          "KP_4": "KP_Left", "KP_5": "KP_Begin", "KP_6": "KP_Right", "KP_7": "KP_Home",
          "KP_8": "KP_Up", "KP_9": "KP_Prior"}


XKB = ctypes.CDLL("libxkbcommon.so.0")


def number(name):
    """The keysym of a name as GDK gives it; for a key it doesn't know that is the number."""
    return int(name, 16) if name.startswith("0x") else Gdk.keyval_from_name(name)


def parse(accelerator):
    """((keysym name, wlroots modifiers), a keypad digit?) of an accelerator
    such as '<Super><Shift>Left', or None."""
    _ok, keyval, mods = Gtk.accelerator_parse(accelerator.replace("Above_Tab", "grave"))
    if not keyval:  # GDK doesn't know every key, such as XF86RFKill
        held, _, name = accelerator.rpartition(">")
        keyval = XKB.xkb_keysym_from_name(name.encode(), 0)
        if not keyval:
            return None
        mods = Gtk.accelerator_parse(f"{held}>a" if held else "a")[2]
    name = Gdk.keyval_name(Gdk.keyval_to_lower(keyval))
    digit = name in KEYPAD
    bits = 0
    for mask, bit in ((Gdk.ModifierType.SHIFT_MASK, 1), (Gdk.ModifierType.CONTROL_MASK, 4),
                      (Gdk.ModifierType.ALT_MASK, 8), (Gdk.ModifierType.SUPER_MASK, 64),
                      (Gdk.ModifierType.META_MASK, 64)):
        if mods & mask:
            bits |= bit
    name = KEYPAD.get(name, name)
    # one name per key (KP_Prior is KP_Page_Up); digits win over the arrows
    # and Page keys printed on the same keypad key
    return (Gdk.keyval_name(number(name)), bits), digit


def _settings(schema_id, path=None):
    source = Gio.SettingsSchemaSource.get_default()
    extensions = "/usr/share/gnome-shell/extensions"
    schema = source.lookup(schema_id, True) if source else None
    if schema is None and schema_id == TILING:  # inside the extension's folder
        folder = os.path.join(extensions, "tiling-assistant@ubuntu.com", "schemas")
        if os.path.exists(os.path.join(folder, "gschemas.compiled")):
            source = Gio.SettingsSchemaSource.new_from_directory(folder, source, False)
            schema = source.lookup(schema_id, False)
    if schema is None:
        return None, None
    return Gio.Settings.new_full(schema, None, path), schema


class Shortcuts:
    """Keeps Zen's table in step with the settings."""

    def __init__(self, reload_zen):
        self.reload_zen = reload_zen
        self.custom = {}      # number -> command line
        self.apps = {}        # accelerator -> command, of apps (parts/app_keys.py)
        self.table = {}       # (keysym name, modifiers) -> command
        self._timer = 0
        self._watched = []    # settings objects, kept alive
        for schema_id in ACTIONS:
            settings, schema = _settings(schema_id)
            if settings:
                settings.connect("changed", lambda *_: self.schedule())
                self._watched.append((schema_id, settings, schema))
        self._custom_settings = []
        self._rules, _schema = _settings("org.gnome.desktop.lockdown")
        if self._rules:
            self._rules.connect("changed", lambda *_: self.schedule())

    def schedule(self):
        from gi.repository import GLib
        if not self._timer:
            self._timer = GLib.timeout_add(300, self._write_now)

    def _write_now(self):
        self._timer = 0
        self.write()
        return False

    def collect(self):
        table = {}
        no_lock = self._rules and self._rules.get_boolean("disable-lock-screen")

        def bind(accelerators, command):
            for accelerator in accelerators:
                found = parse(accelerator) if accelerator else None
                if found is None:
                    continue
                key, digit = found
                if key in RESERVED:
                    key = MOVED.get(key)
                    if key is None:
                        continue
                if digit or key not in table:
                    table[key] = command

        for schema_id, settings, schema in self._watched:
            keys = schema.list_keys()
            if schema_id == DOCK and not settings.get_boolean("hot-keys"):
                continue
            for name, command in ACTIONS[schema_id].items():
                if command.split()[0] in COMING or no_lock and command == "screen-lock":
                    continue
                for key in (name, name + "-static"):  # the media keys of the keyboard
                    if key in keys and settings.get_value(key).get_type_string() == "as":
                        bind(settings.get_strv(key), command)
        self.custom = {}
        self._custom_settings = []
        media = next((s for i, s, _ in self._watched if i == MEDIA), None)
        for number, path in enumerate(media.get_strv("custom-keybindings") if media else []):
            settings, _schema = _settings(CUSTOM, path)
            if settings is None or not settings.get_string("command"):
                continue
            settings.connect("changed", lambda *_: self.schedule())
            self._custom_settings.append(settings)
            self.custom[number] = settings.get_string("command")
            found = parse(settings.get_string("binding"))
            if found and found[0] not in RESERVED:
                table[found[0]] = f"!custom:{number}"
        for accelerator, command in self.apps.items():
            bind([accelerator], command)
        return table

    def write(self):
        self.table = self.collect()
        lines = ["# written by zen-shell from GNOME's keyboard settings"]
        for (name, modifiers), command in sorted(self.table.items()):
            told = 2 if command.startswith("!app-key:") else int(command in REPEATS)
            lines.append(f"{told} {modifiers} {number(name)} {command}")
        with open(PATH + ".tmp", "w") as file:
            file.write("\n".join(lines) + "\n")
        os.replace(PATH + ".tmp", PATH)
        self.reload_zen()
