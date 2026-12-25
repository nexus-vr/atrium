"""Parental controls: the apps that whoever looks after this PC has blocked for you. (Set in
Ubuntu's "Parental Controls"; AccountsService keeps it.)"""
import os
import shutil

from bus import PROPERTIES, SYSTEM
from gi.repository import Gio, GLib

APPS = "com.endlessm.ParentalControls.AppFilter"
known = None  # (only these?, [programs, Flatpaks]); asked for once


def _filter():
    global known
    if known is None:
        try:
            known = Gio.bus_get_sync(SYSTEM).call_sync(
                "org.freedesktop.Accounts", f"/org/freedesktop/Accounts/User{os.getuid()}",
                PROPERTIES, "Get", GLib.Variant("(ss)", (APPS, "AppFilter")), None,
                Gio.DBusCallFlags.NONE, 1000, None).unpack()[0]
        except GLib.Error:  # there are none on this PC
            known = False, []
    return known


def allowed(info):
    """May this app (a Gio.DesktopAppInfo) be shown and started?"""
    only, listed = _filter()
    if not listed and not only:
        return True
    flatpak = info.get_string("X-Flatpak")
    if flatpak:
        there = any(flatpak in (one, *one.split("/")[1:2]) for one in listed if one[:1] != "/")
    else:
        program = shutil.which(info.get_executable() or "") or ""
        there = program in listed or os.path.realpath(program) in listed
    return there == only
