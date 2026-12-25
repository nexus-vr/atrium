"""Notifications: the two services apps talk to (org.freedesktop.Notifications
and GTK's own, org.gtk.Notifications), the list of what came, and which one
pops up next (toast.py draws it). Agents read the list, too."""
import html
import json
import os
import re
import signal
import subprocess
import time
import xml.etree.ElementTree

from gi.repository import Gdk, Gio, GLib

import apps
import rows

FILE = os.path.join(apps.RUNTIME, "zen-notifications.json")
SPEC, SPEC_PATH = "org.freedesktop.Notifications", "/org/freedesktop/Notifications"
GTK, GTK_PATH = "org.gtk.Notifications", "/org/gtk/Notifications"
PER_APP, IN_ALL = 10, 50
EXPIRED, DISMISSED, TAKEN_BACK = 1, 2, 3
LOW, URGENT = 0, 2
NOTHING = 3        # Server.least: not even urgent ones pop up
# other notification services: D-Bus starts one when an app is faster than the
# bar at login. They need a desktop edge to draw on, so nobody would see them.
OTHERS = {"mako", "dunst", "notification-da", "xfce4-notifyd"}
XML = """
<node>
  <interface name="org.freedesktop.Notifications">
    <method name="Notify">
      <arg type="s" direction="in"/><arg type="u" direction="in"/>
      <arg type="s" direction="in"/><arg type="s" direction="in"/>
      <arg type="s" direction="in"/><arg type="as" direction="in"/>
      <arg type="a{sv}" direction="in"/><arg type="i" direction="in"/>
      <arg type="u" direction="out"/>
    </method>
    <method name="CloseNotification"><arg type="u" direction="in"/></method>
    <method name="GetCapabilities"><arg type="as" direction="out"/></method>
    <method name="GetServerInformation">
      <arg type="s" direction="out"/><arg type="s" direction="out"/>
      <arg type="s" direction="out"/><arg type="s" direction="out"/>
    </method>
    <signal name="NotificationClosed"><arg type="u"/><arg type="u"/></signal>
    <signal name="ActionInvoked"><arg type="u"/><arg type="s"/></signal>
    <signal name="ActivationToken"><arg type="u"/><arg type="s"/></signal>
  </interface>
  <interface name="org.gtk.Notifications">
    <method name="AddNotification">
      <arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="a{sv}" direction="in"/>
    </method>
    <method name="RemoveNotification">
      <arg type="s" direction="in"/><arg type="s" direction="in"/>
    </method>
  </interface>
</node>
"""
_TAG = re.compile(r"</?(?:b|i|u)>|<a\s+href=(?:\"[^\"<>]*\"|'[^'<>]*')>|</a>")
_ANY_TAG = re.compile(r"</?[a-zA-Z][^<>]*>")


def _escape(text):
    text = re.sub(r"&(?!(?:amp|quot|apos|lt|gt|#\d+|#x[0-9a-fA-F]+);)", "&amp;", text)
    return text.replace("<", "&lt;").replace(">", "&gt;")


def read_body(text):
    """(markup, plain text) of what an app wrote: bold, italic, underlined
    and links stay, other tags go, and a "<" that is none is just that."""
    text = re.sub(r"<br\s*/?>", "\n", text or "").strip()
    plain = html.unescape(_ANY_TAG.sub("", text))
    out, end = [], 0
    for tag in _ANY_TAG.finditer(text):
        out += [_escape(text[end:tag.start()]), tag[0] if _TAG.fullmatch(tag[0]) else ""]
        end = tag.end()
    markup = "".join(out) + _escape(text[end:])
    try:
        xml.etree.ElementTree.fromstring(f"<x>{markup}</x>")
    except xml.etree.ElementTree.ParseError:  # one that isn't closed
        markup = GLib.markup_escape_text(plain)
    return markup, " ".join(plain.split())


class Policy:
    """Settings > Notifications, for one app ("" if the sender is unknown). An
    app is listed there from its first notification on."""

    def __init__(self, every, desktop):
        self.keep = self.banner = self.sound = True
        self.quiet = not every.get_boolean("show-banners")   # Do Not Disturb
        if not desktop:
            return
        name = re.sub(r"--+", "-", re.sub(r"[^a-z0-9-]", "-", desktop.lower()))
        own = Gio.Settings.new_with_path(
            "org.gnome.desktop.notifications.application",
            f"/org/gnome/desktop/notifications/application/{name}/")
        listed = every.get_strv("application-children")
        if name not in listed:
            own.set_string("application-id", desktop + ".desktop")
            every.set_strv("application-children", listed + [name])
        self.keep, self.sound = own.get_boolean("enable"), own.get_boolean("enable-sound-alerts")
        self.banner = own.get_boolean("show-banners")


class Server(rows.Watched):
    """log: the notifications, oldest first; each a dict (see _add)."""

    def __init__(self, show_app):
        super().__init__()
        self.show_app = show_app    # brings an app's window, or starts it
        self.toast = None           # shows one: toast.Toast sets it
        self.showing, self.waiting, self.least = None, [], LOW
        self.unread = False
        self.presses = {}           # what pressing one of the desktop's own does
        self.other = ""             # who has our place, if somebody does
        self.bus = None
        self.settings = Gio.Settings.new("org.gnome.desktop.notifications")
        self.settings.connect("changed::show-banners", self.touch)
        try:  # from before a restart of the bar
            with open(FILE) as file:
                self.log = [n for n in json.load(file) if n.get("key")]
        except (OSError, ValueError, AttributeError, TypeError):
            self.log = []
        self.next_id = max([n["id"] for n in self.log] + [0]) + 1
        self.interfaces = Gio.DBusNodeInfo.new_for_xml(XML).interfaces
        for name in (SPEC, GTK):
            Gio.bus_own_name(Gio.BusType.SESSION, name, Gio.BusNameOwnerFlags.REPLACE,
                             self._on_bus, self._got, self._lost)

    # --- the services -------------------------------------------------------------

    def _on_bus(self, bus, name):
        self.bus = bus
        interface = next(i for i in self.interfaces if i.name == name)
        bus.register_object(SPEC_PATH if name == SPEC else GTK_PATH, interface,
                            self._call, None, None)

    def _got(self, _bus, name):
        if name == SPEC:
            self.other = ""
            self.touch()

    def _lost(self, bus, name):
        """Somebody else has the name and won't give it. It comes to us when
        they end (we are next in line)."""
        if bus is None or name != SPEC:
            return

        def got(bus, result):
            try:
                pid = bus.call_finish(result).unpack()[0]
                with open(f"/proc/{pid}/comm") as file:
                    self.other = file.read().strip()
            except (GLib.Error, OSError):
                return
            print(f"zen-bar: {self.other} has the notifications", flush=True)
            if self.other in OTHERS:
                os.kill(pid, signal.SIGTERM)
            self.touch()
        bus.call("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                 "GetConnectionUnixProcessID", GLib.Variant("(s)", (SPEC,)), None,
                 Gio.DBusCallFlags.NONE, 3000, None, got)

    def _call(self, _bus, _sender, _path, _interface, method, params, invocation):
        answer = None
        if method == "Notify":
            answer = GLib.Variant("(u)", (self._notify(*params.unpack()),))
        elif method == "CloseNotification":
            self.dismiss(params.unpack()[0], TAKEN_BACK)
        elif method == "GetCapabilities":
            answer = GLib.Variant("(as)", (["actions", "body", "body-hyperlinks", "body-markup",
                                            "icon-static", "persistence", "sound"],))
        elif method == "GetServerInformation":
            answer = GLib.Variant("(ssss)", ("Atrium", "Atrium", "1.0", "1.2"))
        elif method == "AddNotification":
            self._add_gtk(*params.unpack()[:2], params.get_child_value(2))
        elif method == "RemoveNotification":
            for note in self._same(list(params.unpack())):
                self.dismiss(note["id"])
        invocation.return_value(answer)

    def _emit(self, name, types, *values):
        if self.bus:
            self.bus.emit_signal(None, SPEC_PATH, SPEC, name, GLib.Variant(types, values))

    # --- a new one ----------------------------------------------------------------

    def _notify(self, app, replaces, icon, summary, body, actions, hints, timeout):
        nid = replaces or self.next_id
        self.next_id = max(self.next_id, nid + 1)
        desktop = (hints.get("desktop-entry") or "").removesuffix(".desktop")
        markup, plain = read_body(body)
        self._add({
            "id": nid, "key": nid, "app": app, "desktop": desktop,
            "summary": html.unescape(summary), "body": plain, "markup": markup,
            "icon": self._picture(nid, icon, hints), "urgency": hints.get("urgency", 1),
            "actions": [list(pair) for pair in zip(actions[::2], actions[1::2])],
            "resident": bool(hints.get("resident")), "transient": bool(hints.get("transient")),
            "seconds": max(3, min(timeout / 1000, 15)) if timeout > 0 else 0,
        }, not hints.get("suppress-sound") and (hints.get("sound-name"), hints.get("sound-file")))
        return nid

    def tell(self, summary, body, icon, urgent=False, replaces=0, app="", press=None):
        """One of the desktop's own, perhaps about an app; its number."""
        nid = self._notify("Atrium", replaces, icon, summary, body, [],
                           {"urgency": URGENT if urgent else 1, "desktop-entry": app}, 0)
        if press:
            self.presses[nid] = press
        return nid

    def _add_gtk(self, app_id, key, given):
        """One sent by a GTK app (GNotification). It can be pressed after the
        app has ended: its actions go to the app's name on D-Bus."""
        old = self._same([app_id, key])
        nid = old[0]["id"] if old else self.next_id
        self.next_id = max(self.next_id, nid + 1)
        note, actions, targets = given.unpack(), [], {}
        for i, button in enumerate([{"label": "", "action": note.get("default-action", ""),
                                     "target": note.get("default-action-target")}]
                                   + note.get("buttons", [])):
            name = str(i) if i else "default"
            raw = given.lookup_value("buttons", None).get_child_value(i - 1).lookup_value(
                "target", None) if i else given.lookup_value("default-action-target", None)
            if button.get("action"):
                actions.append([name, button.get("label", "")])
                targets[name] = [button["action"], raw.print_(True) if raw else ""]
        icon = given.lookup_value("icon", None)
        self._add({
            "id": nid, "key": [app_id, key], "app": app_id, "desktop": app_id,
            "summary": note.get("title", ""), "body": " ".join(note.get("body", "").split()),
            "markup": GLib.markup_escape_text(note.get("body", "")),
            "icon": self._keep_icon(nid, Gio.Icon.deserialize(icon)) if icon else "",
            "urgency": URGENT if note.get("urgent") else
                       {"low": LOW, "urgent": URGENT}.get(note.get("priority"), 1),
            "actions": actions, "targets": targets, "resident": False, "transient": False,
            "seconds": 0}, (None, None))

    def _same(self, key):
        return [n for n in self.log if n["key"] == key]

    def _add(self, note, sound):
        """note: id, key (id, or [app id, its own id] from a GTK app), app (name),
        desktop (its .desktop name without that), summary, body (plain), markup,
        icon (name or file), urgency, actions ([[key, text]]), resident (stays
        after an action), transient (not for the list), seconds."""
        info = apps.info(note["desktop"] + ".desktop") if note["desktop"] else None
        if info:
            note["app"] = info.get_display_name()
        policy = Policy(self.settings, note["desktop"] if info else "")
        if not policy.keep:
            return
        note["ts"] = time.time()
        self.log = [n for n in self.log if n["id"] != note["id"]] + [note]
        self.unread = self.unread or not note["transient"]
        mine = [n for n in self.log if n["app"] == note["app"]]
        for old in mine[:-PER_APP] or self.log[:-IN_ALL]:
            self.dismiss(old["id"], EXPIRED)
        self._save()
        if policy.banner and note["urgency"] > LOW and (note["urgency"] == URGENT
                                                        or not policy.quiet):
            note["sound"] = [str(s) if s else "" for s in sound or ()] if policy.sound else []
            self._offer(note)

    def _picture(self, nid, icon, hints):
        """An icon name or a picture's path: what the app sent with it."""
        raw = hints.get("image-data") or hints.get("image_data") or hints.get("icon_data")
        if raw:
            width, height, stride, alpha, _bits, _channels, data = raw
            data = bytes(data)
            if 0 < width <= 1024 and 0 < height <= 1024 and len(data) >= stride * (height - 1):
                try:
                    Gdk.MemoryTexture.new(
                        width, height, Gdk.MemoryFormat.R8G8B8A8 if alpha else Gdk.MemoryFormat.R8G8B8,
                        GLib.Bytes.new(data.ljust(stride * height, b"\0")),
                        stride).save_to_png(self._file(nid))
                    return self._file(nid)
                except (GLib.Error, TypeError):
                    pass
        name = hints.get("image-path") or hints.get("image_path") or icon or ""
        return Gio.File.new_for_uri(name).get_path() or "" if name.startswith("file://") else name

    def _keep_icon(self, nid, icon):
        if isinstance(icon, Gio.ThemedIcon):
            return icon.get_names()[0]
        if isinstance(icon, Gio.FileIcon):
            return icon.get_file().get_path() or ""
        if isinstance(icon, Gio.BytesIcon):
            with open(self._file(nid), "wb") as file:
                file.write(icon.get_bytes().get_data())
            return self._file(nid)
        return ""

    @staticmethod
    def _file(nid):
        return os.path.join(apps.RUNTIME, f"zen-notification-{nid}.png")

    # --- popping up ---------------------------------------------------------------

    def _offer(self, note):
        """It pops up now, or after those before it; urgent ones first. An
        update of the one that is shown takes its place."""
        self.waiting = [n for n in self.waiting if n["id"] != note["id"]]
        if self.showing and self.showing["id"] == note["id"]:
            self._show(note)
            return
        self.waiting.append(note)
        self.waiting.sort(key=lambda n: -n["urgency"])
        if self.least:  # held back: later only the last few, the rest is in the list
            self.waiting = self.waiting[-3:]
        self.next()

    def hold(self, least):
        """least: only this urgent ones pop up now (a full-screen video, the lock)."""
        if least == self.least:
            return
        self.least = least
        if least == NOTHING and self.showing:
            self.waiting.insert(0, self.showing)
            self._hide()
        self.next()

    def next(self):
        note = next((n for n in self.waiting if n["urgency"] >= self.least), None)
        if note and not self.showing:
            self.waiting.remove(note)
            self._show(note)

    def _show(self, note):
        self.showing = note
        name, file = note.pop("sound", None) or ("", "")
        if (name or file) and Gio.Settings.new("org.gnome.desktop.sound").get_boolean("event-sounds"):
            try:
                subprocess.Popen(["canberra-gtk-play", *(["-i", name] if name else ["-f", file]),
                                  "-d", "Notification"], stderr=subprocess.DEVNULL)
            except OSError:
                pass
        self.toast.show_note(note, bool(self.waiting))

    def _hide(self):
        self.showing = None
        self.toast.hide_note()

    def over(self):
        """It was there long enough: it stays in the list, still usable."""
        note = self.showing
        self._hide()
        if note["transient"]:
            self.dismiss(note["id"], EXPIRED)
        self.next()

    # --- the list -----------------------------------------------------------------

    def _save(self):
        apps.write(FILE, [n for n in self.log if not n["transient"]])
        self.touch()

    def find(self, nid):
        return next((n for n in self.log if n["id"] == nid), None)

    def dismiss(self, nid, reason=DISMISSED):
        """Gone, wherever it is."""
        note = self.find(nid)
        if note is None:
            return
        self.log.remove(note)
        self.presses.pop(nid, None)
        self.waiting = [n for n in self.waiting if n["id"] != nid]
        if note["icon"] == self._file(nid) and os.path.exists(note["icon"]):
            os.remove(note["icon"])
        if note["key"] == nid:
            self._emit("NotificationClosed", "(uu)", nid, reason)
        self._save()
        if self.showing and self.showing["id"] == nid:
            self._hide()
            self.next()

    def clear(self):
        for note in list(self.log):
            self.dismiss(note["id"])

    def seen(self):
        self.unread = False
        self.touch()

    def act(self, nid, key="default"):
        """Presses it (or one of its buttons). Then it is done, unless it asked
        to stay."""
        note = self.find(nid)
        if note is None:
            return
        info = apps.info(note["desktop"] + ".desktop") if note["desktop"] else None
        token = Gdk.Display.get_default().get_app_launch_context().get_startup_notify_id(
            info, []) or ""
        if note["key"] != nid:
            self._act_gtk(note, key, info, token)
        elif key in [k for k, _text in note["actions"]]:
            self._emit("ActivationToken", "(us)", nid, token)
            self._emit("ActionInvoked", "(us)", nid, key)
        elif nid in self.presses:
            self.presses[nid]()
        elif info:
            self.show_app(info.get_id())
        if not note["resident"]:
            self.dismiss(nid)

    def _act_gtk(self, note, key, info, token):
        app_id = note["key"][0]
        action, target = note["targets"].get(key, ("", ""))
        platform = {name: GLib.Variant("s", token)
                    for name in ("activation-token", "desktop-startup-id")} if token else {}
        method, args = "Activate", GLib.Variant("(a{sv})", (platform,))
        if action.startswith("app."):
            method, args = "ActivateAction", GLib.Variant("(sava{sv})", (
                action[4:], [GLib.Variant.parse(None, target, None, None)] if target else [], platform))

        def done(bus, result):
            try:
                bus.call_finish(result)
            except GLib.Error:  # D-Bus can't start it
                if info:
                    apps.start(info, token=token)
        self.bus.call(app_id, "/" + app_id.replace(".", "/").replace("-", "_"),
                      "org.freedesktop.Application", method, args, None,
                      Gio.DBusCallFlags.NONE, 20000, None, done)
