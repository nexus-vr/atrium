"""GNOME's own small helpers. They run as they are, each a program that wants org.gnome.SessionManager
(manager.py) and little else. What Atrium does by itself isn't here: media keys, power, night
light, keyboard. One that fails doesn't matter to the others."""
import os
import subprocess

from bus import RUNTIME, SESSION, call
from gi.repository import Gio, GLib

LIBEXEC = "/usr/libexec/gsd-"
HELPERS = [
    "rfkill",               # Settings' switches for Bluetooth and airplane mode
    "screensaver-proxy",    # "keep the screen on", as older apps ask for it
    "housekeeping",         # old files in the wastebasket and Temp, thumbnails, a full drive
    "print-notifications",  # "Out of paper"
    "sound",                # another sound theme is heard at once
    "datetime",             # the time zone of where you are
    "a11y-settings",        # starts and ends the screen reader, also at login
    "sharing",              # media and files for your network
    "disk-utility-notify",  # a drive about to fail
]
TRIES = 3
# Ubuntu's that GNOME's session starts through systemd: "a program has crashed" (unless reports are
# sent by themselves) and "there is a new Ubuntu"
UNITS = ["update-notifier-crash.path", "update-notifier-release.path"]
running = {}  # path -> its process


def run(command, tries=TRIES):
    """Starts it; if it breaks, again after a while. It ends with this program."""
    try:
        program = subprocess.Popen(["setpriv", "--pdeathsig", "TERM", *command],
                                   stdin=subprocess.DEVNULL)
    except OSError as error:
        print(f"atrium-session: {command[0]}: {error}", flush=True)
        return
    running[command[0]] = program

    def ended(_pid, status):
        program.returncode = 0
        if running.get(command[0]) is not program:
            return  # stop()
        del running[command[0]]
        if status and tries > 1:
            print(f"atrium-session: {command[0]} ended ({status})", flush=True)
            GLib.timeout_add_seconds(5, lambda: run(command, tries - 1))
    GLib.child_watch_add(GLib.PRIORITY_DEFAULT, program.pid, ended)


def stop(path):
    if path in running:
        running.pop(path).terminate()


def for_x11(windows):
    """Fonts, icons and so on for apps that still use X11. The helper would start the X server, so
    it waits for the first such window."""
    try:
        with open(windows.get_path()) as file:
            there = '"x11":true' in file.read()
    except OSError:
        return
    if there and os.environ.get("DISPLAY"):
        monitor.cancel()
        run([LIBEXEC + "xsettings"])


def start(_quit):
    global monitor
    for name in HELPERS:
        run([LIBEXEC + name])
    for unit in UNITS:
        call(SESSION, "org.freedesktop.systemd1", "/org/freedesktop/systemd1",
             "org.freedesktop.systemd1.Manager", "StartUnit", GLib.Variant("(ss)", (unit, "fail")))
    windows = Gio.File.new_for_path(os.path.join(RUNTIME, "zen-windows.json"))
    monitor = windows.monitor_file(Gio.FileMonitorFlags.NONE, None)
    monitor.connect("changed", lambda *_: monitor.is_cancelled() or for_x11(windows))
    for_x11(windows)
