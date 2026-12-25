"""When GNOME plays a sound: a step of the volume keys, the charger, a drive, and the bell of a
terminal or of an app that can't do what you want (hooks/bell)."""
import os

from common import HOME, Gio, GLib
from sounds import play

STEPS = ("volume_up", "volume_down", "volume_up_fine", "volume_down_fine")


def step(name):
    getattr(shell, "on_" + name)()
    play("audio-volume-change")


def bell():
    if Gio.Settings.new("org.gnome.desktop.wm.preferences").get_boolean("audible-bell"):
        play("bell-window-system")


def charger(*change):
    battery = change[5].unpack()[1].get("OnBattery")
    if battery is not None:
        play("power-unplug" if battery else "power-plug")


def start(desktop_service):
    global shell, drives, system
    shell = desktop_service
    drives = Gio.VolumeMonitor.get()
    drives.connect("drive-connected", lambda *_: play("device-added-media"))
    drives.connect("drive-disconnected", lambda *_: play("device-removed-media"))
    system = Gio.bus_get_sync(Gio.BusType.SYSTEM, None)
    system.signal_subscribe(
        "org.freedesktop.UPower", "org.freedesktop.DBus.Properties", "PropertiesChanged",
        "/org/freedesktop/UPower", None, Gio.DBusSignalFlags.NONE, charger)
    # Zen looks for its hooks in Atrium's settings folder
    hook = os.path.join(GLib.get_user_config_dir(), "zen-desktop", "hooks", "bell")
    if os.path.isdir(os.path.dirname(hook)) and not os.path.lexists(hook):
        os.symlink(os.path.join(HOME, "hooks", "bell"), hook)


WORDS = {"bell": bell,
         **{name.replace("_", "-"): lambda name=name: step(name) for name in STEPS}}
