"""Sharing the screen in calls (org.freedesktop.impl.portal.ScreenCast): the
app asks, you pick a window or everything you see, and a zen-cast of its own
sends the pictures until the app, you or the window ends it."""
import json
import os
import subprocess
import threading

import capture
import who
from common import GLib, Gtk, Panel, app_windows, notify
from service import Interface, Request, Session

MONITOR, WINDOW = 1, 2          # what there is to share
HIDDEN, EMBEDDED = 1, 2         # the pointer: not at all, or in the picture
CSS = "checkbutton.panel-text { color: #a3a3a3; }"


class Picker(Panel):
    """What to share. answer(what, remember): "view", a window's id or None."""

    def __init__(self, app, name, kinds, persist, answer):
        super().__init__(app, "Share", 700, cancel=lambda: self._answer(None))
        self.answer, self.choice = answer, None
        self.label(f"Share with {name}", "panel-title")
        self.label("Pick what others may see. The bar shows a sign while they do; press it to "
                   "stop.").set_max_width_chars(80)
        tiles, self.first = capture.Tiles(), None
        if kinds & MONITOR:
            tiles.grid.append(capture.tile("What I see", "Room, windows, notices",
                                           "video-display-symbolic", self._choice("view"))[0])
        if kinds & WINDOW:
            tiles.windows(who.name_of, lambda w: self._choice(w["id"]))
        self.box.append(tiles)
        # (browsers ask twice for one share, for the preview and for the call, and
        # say so with "until it closes")
        self.remember = Gtk.CheckButton(
            label=f"Let {name} show this again without asking"
            + (", until it closes" if persist == 1 else ""),
            visible=persist > 0, active=persist == 1)
        self.remember.add_css_class("panel-text")
        self.box.append(self.remember)
        _cancel, self.ok = self.buttons(("Cancel", "", self.close),
                                        ("Share", "panel-primary", self._share))
        self.ok.set_sensitive(False)

    def _choice(self, what):
        button = Gtk.ToggleButton(group=self.first)
        self.first = self.first or button
        button.connect("toggled", lambda b: b.get_active() and self._pick(what))
        twice = Gtk.GestureClick()
        twice.connect("released", lambda _g, n, *_: n == 2 and self._share())
        button.add_controller(twice)
        return button

    def _pick(self, what):
        self.choice = what
        self.ok.set_sensitive(True)

    def _share(self):
        if self.choice is not None:
            self._answer(self.choice)
            self.close()

    def _answer(self, what):
        answer, self.answer = self.answer, None
        if answer:
            answer(what, self.remember.get_active())


class ScreenCast(Interface):
    NAME = "org.freedesktop.impl.portal.ScreenCast"
    METHODS = {"CreateSession": ("oosa{sv}", "ua{sv}"), "SelectSources": ("oosa{sv}", "ua{sv}"),
               "Start": ("oossa{sv}", "ua{sv}")}
    PROPERTIES = {"AvailableSourceTypes": ("u", MONITOR | WINDOW),
                  "AvailableCursorModes": ("u", HIDDEN | EMBEDDED), "version": ("u", 5)}

    def __init__(self, bus, path, app):
        super().__init__(bus, path)
        self.app, self.sessions = app, {}

    def CreateSession(self, _handle, session, _app_id, _options):
        self.sessions[session] = Share(self, session)
        return 0, {}

    def SelectSources(self, _handle, session, _app_id, options):
        self.sessions[session].options = options
        return 0, {}

    def Start(self, handle, session, app_id, _parent, _options, call):
        self.sessions[session].start(handle, app_id, call)


class Share(Session):
    """One app's share, from the question to the end."""

    def __init__(self, portal, path):
        super().__init__(portal.bus, path, self._stop)
        self.portal, self.options, self.cast, self.picker = portal, {}, None, None

    def start(self, handle, app_id, call):
        app_id, name = who.asks(self.bus, handle, app_id)
        request = Request(self.bus, handle, lambda: (self._stop(), call.reply(2, {})))

        def answer(what, remember=False):
            self.picker = None
            if what is None:
                request.remove()
                call.reply(1, {})
                return
            threading.Thread(target=self._cast, args=(what, name, remember, request, call),
                             daemon=True).start()
        again = self._remembered()
        if again is not None:
            answer(again, True)
            return
        self.picker = Picker(self.portal.app, name, self.options.get("types", MONITOR) or MONITOR,
                             self.options.get("persist_mode", 0), answer)
        self.picker.present()

    def _remembered(self):
        """What you once allowed for good, if it is still there."""
        vendor, _version, data = self.options.get("restore_data", ("", 0, None))
        if vendor != "atrium" or not isinstance(data, dict):
            return None
        if data["what"] == "view":
            return "view"
        there = [w for w in app_windows() if w["app_id"] == data["app"]]
        return next((w["id"] for w in there if w["id"] == data["window"]),
                    next((w["id"] for w in there if w["title"] == data["title"]), None))

    def _cast(self, what, name, remember, request, call):
        """(In a thread: it takes a moment.)"""
        self.cast = subprocess.Popen(
            [capture.CAST, "share", str(what), name, str(self.options.get("cursor_mode", HIDDEN))],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        line = self.cast.stdout.readline()
        GLib.idle_add(self._casting, json.loads(line) if line else None, what, remember,
                      request, call)
        error = self.cast.stderr.read()  # until it ends (it does when its input closes)
        self.cast.wait()
        GLib.idle_add(self._over, error.strip().split("\n")[-1])

    def _casting(self, stream, what, remember, request, call):
        request.remove()
        if stream is None:
            call.reply(2, {})
            return
        window = next((w for w in app_windows() if w["id"] == what), {})
        results = {"streams": GLib.Variant("a(ua{sv})", [(stream["node"], {
            "source_type": GLib.Variant("u", MONITOR if what == "view" else WINDOW),
            "size": GLib.Variant("(ii)", stream["size"]),
            "position": GLib.Variant("(ii)", (0, 0))})])}
        persist = self.options.get("persist_mode", 0) if remember else 0
        results["persist_mode"] = GLib.Variant("u", persist)
        if persist:
            data = {"what": GLib.Variant("s", "view" if what == "view" else "window"),
                    "window": GLib.Variant("t", window.get("id", 0)),
                    "app": GLib.Variant("s", window.get("app_id", "")),
                    "title": GLib.Variant("s", window.get("title", ""))}
            results["restore_data"] = GLib.Variant("(suv)", (
                "atrium", 1, GLib.Variant("a{sv}", data)))
        call.reply(0, results)

    def _over(self, error):
        if error:
            notify("Sharing stopped", error + ".", "video-display-symbolic")
        self.end()

    def _stop(self):
        self.portal.sessions.pop(self.path, None)
        if self.picker:
            self.picker.answer = None
            self.picker.close()
        if self.cast and self.cast.poll() is None:
            self.cast.terminate()
