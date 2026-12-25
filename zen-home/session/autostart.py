"""Programs that start with the session: Ubuntu's own helpers as in GNOME; an app only once you have
ticked it (shell/parts/autostart.py shows the list); and, if you ticked that too, the apps that
were open when the session ended."""
import glob
import json
import os
import re
import shlex
import subprocess
import time

from bus import RUNTIME, installed, last, settings
from gi.repository import Gio, GLib
from helpers import run, stop
from parental import allowed

FOLDERS = [os.path.join(folder, "autostart")
           for folder in (*reversed(GLib.get_system_config_dirs()), GLib.get_user_config_dir())]
# {"start": [names], "seen": [names that were in the list], "reopen": true or false}
CHOSEN = os.path.join(GLib.get_user_config_dir(), "zen-desktop", "autostart.json")
OPEN = os.path.join(GLib.get_user_state_dir(), "zen", "open-apps.json")
ZEN_OPEN = os.path.join(os.path.dirname(os.path.dirname(os.path.realpath(__file__))),
                        "zen-open", "zen-open")
HELPERS = {
    "gnome-keyring-pkcs11", "gnome-keyring-secrets",
    "geoclue-demo-agent",              # asks you before an app learns where you are
    "org.gnome.Evolution-alarm-notify",  # reminders of your calendars
    "org.gnome.DejaDup.Monitor",       # backups, if you have set up any
    "update-notifier",
}
NOT_HERE = {"nvidia-settings-autostart"}  # for screens of an X server


def entries():
    """{name: its .desktop file} of what is in the folders; yours hide the system's."""
    found = {}
    for folder in FOLDERS:
        for path in glob.glob(folder + "/*.desktop"):
            try:
                found[os.path.basename(path).removesuffix(".desktop")] = \
                    Gio.DesktopAppInfo.new_from_filename(path)
            except TypeError:  # its program isn't installed
                found.pop(os.path.basename(path).removesuffix(".desktop"), None)
    return {name: info for name, info in found.items() if not info.get_is_hidden()
            and (not info.has_key("X-GNOME-Autostart-enabled")
                 or info.get_boolean("X-GNOME-Autostart-enabled"))}


def apps():
    """The entries that wait for your tick."""
    return {name: info for name, info in entries().items()
            if name not in HELPERS | NOT_HERE and info.get_show_in(None) and allowed(info)
            and not (info.get_nodisplay() and not info.get_filename().startswith(FOLDERS[-1]))}


def read(path):
    try:
        with open(path) as file:
            return json.load(file)
    except (OSError, ValueError):
        return {}


def write(path, value):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path + ".new", "w") as file:
        json.dump(value, file)
    os.replace(path + ".new", path)


def now(info):
    """AutostartCondition: "if-exists FILE", "unless-exists FILE" or "GSettings SCHEMA KEY"."""
    kind, _, what = (info.get_string("AutostartCondition") or "").partition(" ")
    if kind in ("if-exists", "unless-exists"):
        there = os.path.exists(os.path.join(GLib.get_user_config_dir(), what))
        return there == (kind == "if-exists")
    if kind == "GSettings":
        schema, key = what.split()
        there = settings(schema)
        return bool(there and there.get_boolean(key))
    return not kind


def launch(name, info):
    """In a scope of its own: it isn't part of this service, and the portal knows whose it is."""
    name = re.sub(r"[^\w.]", lambda m: "".join(f"\\x{b:02x}" for b in m[0].encode()), name,
                  flags=re.ASCII)
    subprocess.Popen(["systemd-run", "--user", "--scope", "--quiet", "--collect",
                      f"--unit=app-atrium-{name}-{time.monotonic_ns()}", "--",
                      "gio", "launch", info.get_filename()], cwd=os.path.expanduser("~"),
                     stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                     stderr=subprocess.DEVNULL, start_new_session=True)


def helper(info):
    """Ends with this service, like the others."""
    run([word for word in shlex.split(info.get_commandline()) if not word.startswith("%")])


def places(info):
    """What asks you before an app learns where you are; without it none does. So it only runs
    while Settings > Privacy > Location is on."""
    global location

    def changed(key="enabled"):
        if key == "enabled":
            helper(info) if location.get_boolean(key) else stop(info.get_commandline())
    location = settings("org.gnome.system.location", changed)
    changed()


def remember():
    """The session ends: which apps are open, if they are to come back. (A window with a profile of
    its own was started in some special way.)"""
    if not read(CHOSEN).get("reopen"):
        return
    found = {}
    for window in read(os.path.join(RUNTIME, "zen-windows.json")) or ():
        app_id = window.get("app_id") or ""
        info = installed(app_id) or installed(app_id.lower())
        if window.get("kind") != "app" or info is None:
            continue
        try:
            with open(f"/proc/{window['pid']}/cmdline") as file:
                if "--user-data-dir" in file.read():
                    continue
        except OSError:
            continue
        found[info.get_id()] = os.path.basename(info.get_executable() or "")
    write(OPEN, found)


def reopen(started):
    """Not what has just been started (the names of those programs)."""
    found = read(OPEN)
    if found:
        os.remove(OPEN)
    for app_id, program in found.items():
        if program not in started:
            subprocess.Popen([ZEN_OPEN, app_id], stdin=subprocess.DEVNULL,
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def begin(name, info):
    if name == "geoclue-demo-agent":
        places(info)
    elif name in HELPERS:
        helper(info)
    else:
        launch(name, info)
    return False


def start(_quit):
    last.append(remember)
    first = "ZEN_SESSION_AGAIN" not in os.environ  # and not after a crash (hooks/session.d)
    yours = read(CHOSEN).get("start", ()) if first else ()
    started = set()
    for name, info in entries().items():
        if not (name in HELPERS or name in yours and info.get_show_in(None)) or not now(info):
            continue
        delay = info.get_string("X-GNOME-Autostart-Delay") or ""
        started.add(os.path.basename(info.get_executable() or ""))
        GLib.timeout_add_seconds(int(delay) if delay.isdigit() else 0, begin, name, info)
    if first:
        reopen(started)
