"""Other people on this PC: who they are, and going to the login screen while this session stays
open."""
import os
import pwd
import threading

import gi

from bus import LOGIND, SYSTEM, call, forbidden, properties, settings
from gi.repository import GLib


def others(done):
    """done(True) if there is somebody to switch to, and it isn't forbidden."""
    saver = settings("org.gnome.desktop.screensaver")
    if forbidden("user-switching") or saver and not saver.get_boolean("user-switch-enabled"):
        done(False)
        return
    properties(SYSTEM, "org.freedesktop.Accounts", "/org/freedesktop/Accounts",
               "org.freedesktop.Accounts", lambda there: done(there.get("HasMultipleUsers", False)))


def switch(failed):
    """The monitor shows Ubuntu's login screen. (Lock this session before.)"""
    def work():
        try:
            gi.require_version("Gdm", "1.0")
            from gi.repository import Gdm
            Gdm.goto_login_session_sync(None)
        except (GLib.Error, ImportError, ValueError) as error:
            why = getattr(error, "message", str(error))
            GLib.idle_add(lambda: failed(why) and False)
    threading.Thread(target=work, daemon=True).start()


def here(done):
    """done(names) of the others who are logged in; an app of theirs may have unsaved work, too."""
    names, left = [], []

    def one(path, user):
        def told(there):
            left.remove(path)
            if there.get("Class") == "user" and there.get("State") != "closing":
                try:
                    name = pwd.getpwnam(user).pw_gecos.split(",")[0] or user
                except KeyError:
                    name = user
                names.append(name + (" (remote)" if there.get("Remote") else ""))
            if not left:
                done(sorted(set(names)))
        properties(SYSTEM, LOGIND[0], path, LOGIND[0] + ".Session", told)

    def listed(values, _error):
        others_ = [(path, user) for _id, uid, user, _seat, path in values[0]
                   if uid != os.getuid()] if values else []
        left.extend(path for path, _user in others_)
        for path, user in others_:
            one(path, user)
        if not others_:
            done([])
    call(SYSTEM, *LOGIND, "ListSessions", done=listed)
