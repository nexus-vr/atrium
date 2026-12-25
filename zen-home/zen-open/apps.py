"""The installed apps and how they start in Zen: the launcher, the bar and
zen-open all go through here."""
import functools
import importlib
import json
import os
import re
import shlex
import subprocess
import sys
import time

import gi

gi.require_version("GioUnix", "2.0")
from gi.repository import Gio, GioUnix, GLib  # noqa: E402

RUNTIME = os.environ.get("XDG_RUNTIME_DIR") or f"/run/user/{os.getuid()}"
SESSION_ENV = os.path.join(RUNTIME, "zen-session.env")  # from session-start and zen-theme
USAGE_FILE = os.path.expanduser("~/.local/state/zen/app-usage.json")
HOME = os.path.dirname(os.path.dirname(os.path.realpath(__file__)))  # zen-home, the folder
KITTY_THEME = os.path.join(os.path.dirname(HOME), "theme", "kitty")
if not os.access(KITTY_THEME, os.W_OK):  # installed: zen-theme writes the user's own
    KITTY_THEME = os.path.expanduser("~/.local/share/atrium/kitty")
SETTINGS = "org.gnome.Settings.desktop"
# apps that only work inside GNOME Shell itself
SHELL_ONLY = {"org.gnome.Extensions.desktop"}
CHROMIUM_BINARIES = {"google-chrome", "google-chrome-stable", "chromium",
                     "chromium-browser", "chrome"}


@functools.cache
def _session(module):
    """A part of the session service, or None if it is broken."""
    folder = os.path.join(HOME, "session")
    if folder not in sys.path:
        sys.path.append(folder)
    try:
        return importlib.import_module(module)
    except Exception as error:  # noqa: BLE001
        print(f"left out {module}: {error}", file=sys.stderr)
        return None


def allowed(app):
    """Whether parental controls let you use it."""
    parental = _session("parental")
    return parental is None or parental.allowed(app)


def forbidden(what):
    """Has whoever looks after this PC forbidden it: lock-screen, log-out ..."""
    bus = _session("bus")
    return bus is not None and bus.forbidden(what)


def shown(app):
    """Whether an app belongs in menus here. Zen runs GNOME's apps, so those
    marked OnlyShowIn=GNOME (Settings, Help) count as shown too."""
    if app.get_id() in SHELL_ONLY or not allowed(app):
        return False
    return app.should_show() or (
        not app.get_nodisplay() and "GNOME" in (app.get_string("OnlyShowIn") or "").split(";"))


def info(app_id):
    """An installed app by its .desktop name, or None."""
    try:
        return GioUnix.DesktopAppInfo.new(app_id)
    except TypeError:
        return None


_of_window, _monitor = {}, None


def of_window(app_id):
    """The installed app a window's app id belongs to, or None."""
    global _monitor
    if _monitor is None:  # apps come and go: look again then
        _monitor = Gio.AppInfoMonitor.get()
        _monitor.connect("changed", lambda *_: _of_window.clear())
    if app_id not in _of_window:
        found = next(filter(None, (info(name + ".desktop") for name in (
            app_id, app_id.lower(), app_id.split(".")[-1].lower()))), None)
        wanted = app_id.lower()
        _of_window[app_id] = found or next((
            app for app in Gio.AppInfo.get_all() if wanted and (
                (app.get_startup_wm_class() or "").lower() == wanted
                or (app.get_id() or "").lower().startswith(wanted))), None)
    return _of_window[app_id]


@functools.cache
def two_cards():
    """Whether this PC has a second, faster graphics card."""
    try:
        return Gio.bus_get_sync(Gio.BusType.SYSTEM, None).call_sync(
            "net.hadess.SwitcherooControl", "/net/hadess/SwitcherooControl",
            "org.freedesktop.DBus.Properties", "Get",
            GLib.Variant("(ss)", ("net.hadess.SwitcherooControl", "HasDualGpu")), None,
            Gio.DBusCallFlags.NO_AUTO_START, 300, None).unpack()[0]
    except GLib.Error:
        return False


def session():
    """The variables of the running Zen session, {} if none is running."""
    try:
        with open(SESSION_ENV) as file:
            values = dict(line.rstrip("\n").split("=", 1) for line in file if "=" in line)
    except OSError:
        return {}
    display = values.get("WAYLAND_DISPLAY")
    return values if display and os.path.exists(os.path.join(RUNTIME, display)) else {}


def environment(app_id=None):
    """What an app starts with: the session as it is now (the look can have
    changed since login), and nothing that is only the bar's or launcher's."""
    env = dict(os.environ)
    env.pop("GDK_DEBUG", None)
    env.update(session(), XDG_RUNTIME_DIR=RUNTIME)
    env.setdefault("DBUS_SESSION_BUS_ADDRESS", f"unix:path={RUNTIME}/bus")
    # Let Atrium read apps (zen-look): Chrome and Qt apps only share what's
    # on screen through the accessibility interface when asked to.
    env.setdefault("ACCESSIBILITY_ENABLED", "1")
    env.setdefault("QT_LINUX_ACCESSIBILITY_ALWAYS_ON", "1")
    # terminals in Zen: the shadcn theme, readable by the agent (private socket)
    env.setdefault("KITTY_CONFIG_DIRECTORY", KITTY_THEME)
    if app_id == SETTINGS and "GNOME" not in env.get("XDG_CURRENT_DESKTOP", "").split(":"):
        env["XDG_CURRENT_DESKTOP"] = "GNOME"  # it refuses to run under any other name
    return env


def words(info, uris=(), action=None):
    """(the command line of an app or one of its actions, uris still to open:
    some apps take one per start)."""
    line = info.get_commandline() or info.get_executable() or ""
    if action:
        file = GLib.KeyFile()
        file.load_from_file(info.get_filename(), GLib.KeyFileFlags.NONE)
        line = file.get_string(f"Desktop Action {action}", "Exec")
    paths = [Gio.File.new_for_uri(uri).get_path() or uri for uri in uris]
    out, left = [], list(uris)
    for word in shlex.split(line):
        if word in ("%u", "%f"):
            out += (list(uris) if word == "%u" else paths)[:1]
            left = left[1:]
        elif word in ("%U", "%F"):
            out += uris if word == "%U" else paths
            left = []
        elif word == "%i":
            icon = info.get_string("Icon")
            out += ["--icon", icon] if icon else []
        elif word == "%c":
            out.append(info.get_name())
        elif word == "%k":
            out.append(info.get_filename() or "")
        elif len(word) == 2 and word.startswith("%"):
            continue
        else:
            out.append(word.replace("%%", "%"))
    if not out:
        raise OSError("no command to run")
    if len(left) == len(uris):  # it says nothing about files: at the end, as elsewhere
        out, left = out + paths, []
    return out, left


def start(info, uris=(), action=None, fast=None, token=None, options=()):
    """Starts an app by its Exec line: D-Bus activation would start it with the
    D-Bus daemon's environment, which can point at another desktop. It runs in
    a scope of its own, so it stays when the one who started it ends.
    fast: on the faster graphics card of two (None: as the app wants it).
    token: from the click that started it, for its first window.
    options: words after its command."""
    app_id = info.get_id() or ""
    env = environment(app_id)
    if token:
        env.update(XDG_ACTIVATION_TOKEN=token, DESKTOP_STARTUP_ID=token)
    command, left = words(info, uris, action)
    command += options
    if os.path.basename(command[0]) in CHROMIUM_BINARIES:
        command.insert(1, "--force-renderer-accessibility")
    folder = info.get_string("Path") or ""
    folder = folder if os.path.isdir(folder) else os.path.expanduser("~")
    if info.get_boolean("Terminal"):
        command = ["xdg-terminal-exec", f"--dir={folder}", "--", *command]
    if fast is None:
        fast = info.get_boolean("PrefersNonDefaultGPU") and two_cards()
    if fast:
        command = ["switcherooctl", "launch", *command]
    if os.path.exists(os.path.join(RUNTIME, "systemd", "private")):
        name = re.sub(r"[^\w.]", lambda m: "".join(f"\\x{b:02x}" for b in m[0].encode()),
                      app_id.removesuffix(".desktop"), flags=re.ASCII)
        command = ["systemd-run", "--user", "--scope", "--quiet", "--collect",
                   f"--unit=app-atrium-{name}-{time.monotonic_ns()}", "--", *command]
    note_launching(info.get_name())
    subprocess.Popen(command, env=env, cwd=folder, stdin=subprocess.DEVNULL,
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
    if left:
        start(info, left, action, fast)


def default_app(uri):
    """The app that opens a website or file, None if none does."""
    scheme = GLib.uri_parse_scheme(uri)
    try:
        return (Gio.AppInfo.get_default_for_uri_scheme(scheme) if scheme != "file" else None) \
            or Gio.File.new_for_uri(uri).query_default_handler(None)
    except GLib.Error:
        return None


def settings(panel):
    """GNOME's Settings, on one of its pages."""
    start(info(SETTINGS), [panel])


def desktop(word):
    """Asks the desktop service: "logout", "screenshot-ui" ... (shell/zen-shell)."""
    command = [os.path.join(HOME, "lock", "zen-lock")] if word == "lock" else \
        [os.path.join(HOME, "shell", "zen-shell"), word]
    subprocess.Popen(command, env=environment(), stdin=subprocess.DEVNULL,
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)


def write(path, value):
    try:
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path + ".tmp", "w") as file:
            json.dump(value, file)
        os.replace(path + ".tmp", path)
    except OSError:
        pass


def note_launching(name):
    """Tells the top bar an app is starting ("Opening Files…" until its window
    shows): the windows open now, so it can tell when a new one arrives."""
    try:
        with open(os.path.join(RUNTIME, "zen-windows.json")) as file:
            before = [w["id"] for w in json.load(file)]
    except (OSError, ValueError, KeyError, TypeError):
        before = []
    write(os.path.join(RUNTIME, "zen-launching.json"),
          {"name": name, "ts": time.time(), "windows": before})


def usage():
    try:
        with open(USAGE_FILE) as file:
            return json.load(file)
    except (OSError, ValueError):
        return {}


def record(app_id):
    """Remembers that an app was opened, for the launcher's Recent row. Not
    while $XDG_RUNTIME_DIR/zen-testing exists (test runs and benchmarks open
    apps nobody asked for)."""
    if not app_id or os.path.exists(os.path.join(RUNTIME, "zen-testing")):
        return
    used = usage()
    used[app_id] = [used.get(app_id, [0, 0])[0] + 1, time.time()]
    if app_id in used.get("_hidden", []):
        used["_hidden"].remove(app_id)  # opened again: back in Recent
    write(USAGE_FILE, used)
