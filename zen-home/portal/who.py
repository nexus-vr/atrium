"""Which app asks, and which app a window belongs to."""
import os

import gi

gi.require_version("GioUnix", "2.0")
from gi.repository import Gio, GioUnix, GLib  # noqa: E402

from common import windows  # noqa: E402

_found = {}


def installed(app_id):
    """The installed app a window's app id belongs to, or None."""
    if app_id not in _found:
        wanted = app_id.lower()
        for name in (app_id, wanted, wanted.split(".")[-1]):
            try:
                _found[app_id] = GioUnix.DesktopAppInfo.new(name + ".desktop")
                break
            except TypeError:
                pass
        else:
            _found[app_id] = next((a for a in Gio.AppInfo.get_all() if wanted and
                                   (a.get_startup_wm_class() or "").lower() == wanted), None)
    return _found[app_id]


def name_of(app_id):
    app = installed(app_id) if app_id else None
    return app.get_name() if app else app_id


def _pid(bus, handle):
    """The process behind /org/freedesktop/portal/desktop/request/1_234/TOKEN,
    which :1.234 on the bus asked for."""
    try:
        name = ":" + handle.split("/")[6].replace("_", ".")
        return bus.call_sync("org.freedesktop.DBus", "/org/freedesktop/DBus",
                             "org.freedesktop.DBus", "GetConnectionUnixProcessID",
                             GLib.Variant("(s)", (name,)), None, Gio.DBusCallFlags.NONE,
                             1000, None).unpack()[0]
    except (GLib.Error, IndexError):
        return 0


def asks(bus, handle, app_id):
    """(app id, name) of the app behind a question. Apps that aren't boxed in
    often don't say who they are: then it's whose window the process has."""
    if not app_id:
        pid = _pid(bus, handle)
        app_id = next((w["app_id"] for w in windows() if pid and w.get("pid") == pid), "")
        if not app_id and pid:
            try:
                return "", os.path.basename(os.readlink(f"/proc/{pid}/exe"))
            except OSError:
                pass
    return app_id, name_of(app_id) or "An app"
