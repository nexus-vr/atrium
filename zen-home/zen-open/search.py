"""What the launcher finds besides apps: the desktop's own commands, results
of other apps (GNOME's search providers, as set in Settings > Search), files,
apps to install and the web."""
import collections
import glob
import http.client
import json
import os
import socket
import subprocess
import threading
import urllib.parse

from gi.repository import Gdk, Gio, GLib

import apps

PROVIDER = "org.gnome.Shell.SearchProvider2"
AGENT = os.path.join(apps.HOME, "agent", "zen-agent")
FILES, STORE = "org.gnome.Nautilus.desktop", "snap-store_snap-store.desktop"
SNAPD = "/run/snapd.socket"
WEB = "https://www.google.com/search?client=ubuntu&channel=fs&ie=utf-8&oe=utf-8&q="  # (Ubuntu's)
ROWS = 4             # of one app
TYPING_MS = 150      # nobody is asked while you type on
IN_ORDER_MS = 300    # who answers later comes at the end: nothing moves under your ray
STORE_MS = 500

# name, icon, what else you may call it, the desktop service's word
COMMANDS = (
    ("Lock", "system-lock-screen-symbolic", "screen", "lock"),
    ("Log out…", "system-log-out-symbolic", "logout sign off", "logout"),
    ("Suspend", "weather-clear-night-symbolic", "sleep standby", "suspend"),
    ("Restart…", "system-reboot-symbolic", "reboot", "restart"),
    ("Shut down…", "system-shutdown-symbolic", "shutdown power off poweroff halt", "poweroff"),
    ("Take a screenshot", "camera-photo-symbolic", "screencast snip capture record", "screenshot-ui"),
    ("Run a command…", "utilities-terminal-symbolic", "execute", "run"),
)

Row = collections.namedtuple("Row", "name detail icon run")
Section = collections.namedtuple("Section", "title more rows")   # more: opens the app, or None


def readable(picture):
    """GNOME's shell is always dark, so apps draw letters in white for it: in the
    light look, those get the colour of our text."""
    import atrium_theme
    pixels = bytearray(picture.get_data())
    drawn = pixels[3::4]
    if atrium_theme.is_dark() or any(
            value < 250 for i in range(3) for value, seen in zip(pixels[i::4], drawn) if seen):
        return picture
    for i, value in enumerate(bytes.fromhex(atrium_theme.color("#fafafa")[1:])):
        pixels[i::4] = bytes([value]) * len(drawn)
    return GLib.Bytes.new(bytes(pixels))


def is_sentence(text):
    """Something to ask Atrium, not to look up ("2 + 2" is none)."""
    return sum(any(c.isalpha() for c in word) for word in text.split()) >= 3


class Commands:
    def ask(self, text, _still, found):
        words = text.casefold().split()
        found(Section("", None, [
            Row(name, "", Gio.ThemedIcon.new(icon), lambda w=word: apps.desktop(w))
            for name, icon, more, word in COMMANDS
            if len(text) > 1 and all(any(known.startswith(w) for known in
                                         f"{name} {more}".casefold().split()) for w in words)]))


class Provider:
    """An app that answers searches."""

    def __init__(self, info, bus_name, path):
        self.info, self.bus_name, self.path = info, bus_name, path

    def _call(self, method, kind, values, done=lambda answer: None):
        def got(bus, result):
            try:
                done(bus.call_finish(result))
            except GLib.Error:
                done(None)
        Gio.bus_get_sync(Gio.BusType.SESSION, None).call(
            self.bus_name, self.path, PROVIDER, method, GLib.Variant(kind, values), None,
            Gio.DBusCallFlags.NONE, 10000, None, got)

    def ask(self, text, _still, found):
        terms = text.split()

        def section(answer):
            metas = answer.get_child_value(0) if answer else ()
            found(Section(self.info.get_display_name(),
                          lambda: self._call("LaunchSearch", "(asu)", (terms, 0)),
                          [self._row(metas.get_child_value(i), terms)
                           for i in range(metas.n_children())] if answer else []))

        def results(answer):
            ids = answer.unpack()[0][:ROWS] if answer else []
            if ids:
                self._call("GetResultMetas", "(as)", (ids,), section)
            else:
                section(None)
        self._call("GetInitialResultSet", "(as)", (terms,), results)

    def _row(self, meta, terms):
        def text(key):
            value = meta.lookup_value(key, GLib.VariantType("s"))
            return value.get_string() if value else ""
        result, copy = text("id"), text("clipboardText")

        def run():
            if copy:
                Gdk.Display.get_default().get_clipboard().set(copy)
            if self.info.get_id() == apps.SETTINGS:  # (its provider starts it as it was started)
                apps.settings(result)
            else:
                self._call("ActivateResult", "(sasu)", (result, terms, 0))
        return Row(text("name"), " ".join(text("description").split()), self._icon(meta), run)

    def _icon(self, meta):
        icon = meta.lookup_value("icon", None) or meta.lookup_value("gicon", None)
        if icon:
            return Gio.Icon.deserialize(icon)
        pixels = meta.lookup_value("icon-data", GLib.VariantType("(iiibiiay)"))
        if pixels:
            width, height, stride, alpha = (pixels.get_child_value(i).unpack() for i in range(4))
            picture = pixels.get_child_value(6).get_data_as_bytes()
            return Gdk.MemoryTexture.new(
                width, height, Gdk.MemoryFormat.R8G8B8A8 if alpha else Gdk.MemoryFormat.R8G8B8,
                readable(picture) if alpha else picture, stride)
        return self.info.get_icon()


class Files:
    """By name, in your folders."""

    def ask(self, text, _still, found):
        def work():
            try:
                out = subprocess.run([AGENT, "files", "action=search", f"query={text}",
                                      f"limit={ROWS}"], capture_output=True, text=True,
                                     timeout=6).stdout
            except (OSError, subprocess.SubprocessError):
                out = ""
            rows = [self._row(line.strip()) for line in out.splitlines() if line.startswith("/")]
            GLib.idle_add(found, Section("Files", None, rows))
        if len(text) > 2:
            threading.Thread(target=work, daemon=True).start()
        else:
            found(Section("Files", None, []))

    @staticmethod
    def _row(path):
        folder, name = os.path.split(path.rstrip("/"))
        kind = "inode/directory" if path.endswith("/") else \
            Gio.content_type_guess(name, None)[0] or "text/plain"
        uri = Gio.File.new_for_path(path).get_uri()

        def run():
            app = apps.default_app(uri)
            if app:
                apps.start(app, [uri])
            else:  # nothing opens it: there it is, at least
                apps.start(apps.info(FILES), options=["--select", uri])
        return Row(name, folder.replace(os.path.expanduser("~"), "~", 1),
                   Gio.content_type_get_symbolic_icon(kind), run)


class Store:
    """Snaps to install, as on Ubuntu; the snap service asks its store."""

    def __init__(self, info):
        self.info = info

    def ask(self, text, still, found):
        def work():
            rows = []
            try:
                link = http.client.HTTPConnection("snapd", timeout=8)
                link.sock = socket.socket(socket.AF_UNIX)
                link.sock.settimeout(8)
                link.sock.connect(SNAPD)
                link.request("GET", "/v2/find?" + urllib.parse.urlencode({"q": text}))
                snaps = json.load(link.getresponse())["result"]
                rows = [Row(snap.get("title") or snap["name"], snap.get("summary", ""),
                            self.info.get_icon(),
                            lambda name=snap["name"]: apps.start(self.info, [f"snap://{name}"]))
                        for snap in snaps if snap.get("status") in ("available", "priced")]
            except (OSError, ValueError, KeyError, TypeError, http.client.HTTPException):
                pass
            GLib.idle_add(found, Section(
                self.info.get_display_name(),
                lambda: apps.start(self.info, options=["--search", text]), rows[:ROWS]))

        def ask():
            network = Gio.NetworkMonitor.get_default()
            if still() and network.get_network_available() and not network.get_network_metered():
                threading.Thread(target=work, daemon=True).start()
            else:
                found(Section("", None, []))
            return False
        GLib.timeout_add(STORE_MS, ask)


class Web:
    """The last row, as on Ubuntu."""

    def ask(self, text, _still, found):
        browser = Gio.AppInfo.get_default_for_uri_scheme("https")

        def run():
            if "firefox" in browser.get_id():  # it knows the search engine you chose
                apps.start(browser, options=["--new-tab", "--search", text])
            else:
                apps.start(browser, [WEB + urllib.parse.quote(text)])
        found(Section("", None, [Row(f"Search the web for “{text}”", "", browser.get_icon(), run)]
                      if browser else []))


def _sources(settings):
    """Everybody to ask, in the order of the answers."""
    if settings.get_boolean("disable-external"):
        return [Commands(), Web()]
    on, off, order = (settings.get_strv(k) for k in ("enabled", "disabled", "sort-order"))
    providers, seen = [], {FILES}
    for folder in [GLib.get_user_data_dir(), *GLib.get_system_data_dirs()]:
        for path in glob.glob(f"{folder}/gnome-shell/search-providers/*.ini"):
            file, group = GLib.KeyFile(), "Shell Search Provider"
            try:
                file.load_from_file(path, GLib.KeyFileFlags.NONE)
                values = {key: file.get_value(group, key) for key in file.get_keys(group)[0]}
            except GLib.Error:
                continue
            app_id = values.get("DesktopId", "")
            info = apps.info(app_id)
            if info and app_id not in seen and values.get("Version") == "2" and (
                    app_id in on if values.get("DefaultDisabled") == "true" else app_id not in off):
                providers.append(Provider(info, values["BusName"], values["ObjectPath"]))
            seen.add(app_id)
    order.insert(0, apps.SETTINGS)
    providers.sort(key=lambda p: (order.index(p.info.get_id()) if p.info.get_id() in order
                                  else len(order), p.info.get_display_name().casefold()))
    store = apps.info(STORE)
    return [Commands(), *providers, *([Files()] if FILES not in off else []),
            *([Store(store)] if store and STORE not in off else []), Web()]


class Search:
    """Asks everybody at once. first(sections): what came in time, in order;
    late(section): one that took longer."""

    def __init__(self, first, late):
        self.first, self.late = first, late
        self.text, self.timers, self.sources = "", [], None
        self.settings = Gio.Settings.new("org.gnome.desktop.search-providers")
        self.settings.connect("changed", lambda *_: setattr(self, "sources", None))

    def start(self, text):
        """"" stops it."""
        self.text, self.answers = text, None
        while self.timers:
            GLib.source_remove(self.timers.pop())
        if text:
            self.timers.append(GLib.timeout_add(TYPING_MS, self._ask, text))

    def _ask(self, text):
        self.timers = [GLib.timeout_add(IN_ORDER_MS, self._show)]
        self.sources = self.sources or _sources(self.settings)
        self.answers = [None] * len(self.sources)
        for i, source in enumerate(self.sources):
            source.ask(text, lambda: self.text == text,
                       lambda section, i=i: self._found(text, i, section))
        return False

    def _found(self, text, i, section):
        if text != self.text:
            return
        if self.answers is None:
            if section.rows:
                self.late(section)
            return
        self.answers[i] = section
        if all(self.answers) and self.timers:
            GLib.source_remove(self.timers.pop())
            self._show()

    def _show(self):
        self.timers, answers, self.answers = [], self.answers, None
        self.first([section for section in answers if section and section.rows])
        return False
