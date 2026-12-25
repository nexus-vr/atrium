"""Keys that reach an app wherever you are, such as push to talk in a call
(org.freedesktop.impl.portal.GlobalShortcuts). Settings asks you, and keeps what you chose (Settings
> Apps, too); while the app runs, shell/parts/app_keys.py has the keys, from zen-app-keys.json."""
import json
import os

import who
from common import RUNTIME, Gio, GLib
from service import Interface, Session

KEYS = os.path.join(RUNTIME, "zen-app-keys.json")  # [[accelerator, session, shortcut's id], ...]
STORE = "org.gnome.settings-daemon.global-shortcuts"
ASKS = "org.gnome.Settings.GlobalShortcutsProvider"  # GNOME's own dialog
MODIFIERS = {"CTRL": "<Control>", "SHIFT": "<Shift>", "ALT": "<Alt>", "LOGO": "<Super>",
             "NUM": ""}


def accelerator(trigger):
    """CTRL+ALT+j, as apps say it, for GTK."""
    return "".join(MODIFIERS.get(part, part) for part in trigger.split("+"))


class GlobalShortcuts(Interface):
    NAME = "org.freedesktop.impl.portal.GlobalShortcuts"
    METHODS = {"CreateSession": ("oosa{sv}", "ua{sv}"),
               "BindShortcuts": ("ooa(sa{sv})sa{sv}", "ua{sv}"),
               "ListShortcuts": ("oo", "ua{sv}")}
    PROPERTIES = {"version": ("u", 1)}
    SIGNALS = {"Activated": "osta{sv}", "Deactivated": "osta{sv}",
               "ShortcutsChanged": "oa(sa{sv})"}

    def __init__(self, bus, path, _app):
        super().__init__(bus, path)
        self.sessions = {}
        self.write()
        bus.signal_subscribe("dev.atrium.Shell", "dev.atrium.Shell", "AppKey", None, None,
                             Gio.DBusSignalFlags.NONE, self._pressed)

    def CreateSession(self, handle, session, app_id, _options):
        app_id, name = who.asks(self.bus, handle, app_id)
        self.sessions[session] = Keys(self, session, app_id or name)
        return 0, {}

    def BindShortcuts(self, _handle, session, shortcuts, _parent, _options, call):
        self.sessions[session].bind(shortcuts, call)

    def ListShortcuts(self, _handle, session):
        return 0, {"shortcuts": GLib.Variant("a(sa{sv})", self.sessions[session].told())}

    def write(self):
        with open(KEYS + ".tmp", "w") as file:
            json.dump([[key, session, shortcut] for session, keys in self.sessions.items()
                       for shortcut, about in keys.bound for key in about.get("shortcuts", [])],
                      file)
        os.replace(KEYS + ".tmp", KEYS)

    def _pressed(self, _bus, _sender, _path, _interface, _signal, params):
        session, shortcut, down = params.unpack()
        if session in self.sessions:
            self.emit("Activated" if down else "Deactivated", session, shortcut,
                      GLib.get_monotonic_time() // 1000, {})


class Keys(Session):
    """What one app that runs has."""

    def __init__(self, portal, path, app_id):
        super().__init__(portal.bus, path, self._gone)
        self.portal, self.app_id, self.bound, self.store = portal, app_id, [], None

    def bind(self, wanted, call):
        def chosen(bus, result):
            try:
                self.bound = bus.call_finish(result).unpack()[0]
            except GLib.Error as error:
                call.reply(1 if "ancel" in error.message else 2, {})
                return
            self.store = Gio.Settings.new_with_path(
                STORE + ".application", "/%s/%s/" % (STORE.replace(".", "/"), self.app_id))
            self.store.connect("changed::shortcuts", self._changed)
            self.portal.write()
            call.reply(0, {"shortcuts": GLib.Variant("a(sa{sv})", self.told())})
        asked = [(shortcut, {key: GLib.Variant("s", value) for key, value in (
            ("description", about.get("description", shortcut)),
            ("preferred_trigger", accelerator(about.get("preferred_trigger", "")))) if value})
            for shortcut, about in wanted]
        self.bus.call(ASKS, "/" + ASKS.replace(".", "/"), ASKS, "BindShortcuts",
                      GLib.Variant("(ssa(sa{sv}))", (self.app_id, "", asked)), None,
                      Gio.DBusCallFlags.NONE, GLib.MAXINT, None, chosen)

    def told(self):
        """As the app hears it."""
        return [(shortcut, {
            "description": GLib.Variant("s", about.get("description", "")),
            "trigger_description": GLib.Variant("s", " or ".join(about.get("shortcuts", [])))})
            for shortcut, about in self.bound]

    def _changed(self, *_):
        """In Settings, while the app runs."""
        self.bound = self.store.get_value("shortcuts").unpack()
        self.portal.write()
        self.portal.emit("ShortcutsChanged", self.path, self.told())

    def _gone(self):
        self.portal.sessions.pop(self.path, None)
        self.portal.write()
