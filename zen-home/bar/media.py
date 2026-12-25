"""What is playing (MPRIS: Spotify, browsers, video players), with its
picture and buttons, as in GNOME's notification list."""
import threading
import urllib.request

from gi.repository import Gdk, Gio, GLib, Gtk

PREFIX = "org.mpris.MediaPlayer2."
PATH = "/org/mpris/MediaPlayer2"
PLAYER = "org.mpris.MediaPlayer2.Player"
BIGGEST = 8 << 20    # bytes of a picture from the web


class Media(Gtk.Box):
    def __init__(self):
        super().__init__(orientation=Gtk.Orientation.VERTICAL, spacing=6)
        self.players = {}   # bus name -> (proxy, row)
        self.set_visible(False)
        self.bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
        self.bus.signal_subscribe(
            "org.freedesktop.DBus", "org.freedesktop.DBus", "NameOwnerChanged",
            "/org/freedesktop/DBus", None, Gio.DBusSignalFlags.NONE, self._owner)
        self.bus.call("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                      "ListNames", None, None, Gio.DBusCallFlags.NONE, 5000, None,
                      lambda bus, result: [self._add(name) for name
                                           in bus.call_finish(result).unpack()[0]])

    def _owner(self, _bus, _sender, _path, _iface, _signal, params):
        name, _old, new = params.unpack()
        if new:
            self._add(name)
        else:
            self._remove(name)

    def _add(self, name):
        # (playerctld only repeats the others)
        if not name.startswith(PREFIX) or name == PREFIX + "playerctld" or name in self.players:
            return
        self.players[name] = None

        def ready(_source, result):
            try:
                proxy = Gio.DBusProxy.new_finish(result)
            except GLib.Error:
                self.players.pop(name, None)
                return
            if name not in self.players:
                return
            row = Player(proxy, self._show)
            self.players[name] = (proxy, row)
            self.append(row)
            proxy.connect("g-properties-changed", lambda *_: row.fill())
            row.fill()
        Gio.DBusProxy.new(self.bus, Gio.DBusProxyFlags.NONE, None, name, PATH, PLAYER,
                          None, ready)

    def _remove(self, name):
        entry = self.players.pop(name, None)
        if entry:
            self.remove(entry[1])
        self._show()

    def _show(self):
        self.set_visible(any(e and e[1].get_visible() for e in self.players.values()))


class Player(Gtk.Box):
    def __init__(self, proxy, changed):
        super().__init__(spacing=10)
        self.add_css_class("media")
        self.proxy, self.changed, self.art_url = proxy, changed, None
        self.art = Gtk.Image(icon_name="audio-x-generic-symbolic", pixel_size=44)
        self.art.add_css_class("media-art")
        self.append(self.art)
        texts = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, hexpand=True,
                        valign=Gtk.Align.CENTER)
        self.title = Gtk.Label(xalign=0, ellipsize=3, max_width_chars=22)
        self.title.add_css_class("qs-text")
        self.artist = Gtk.Label(xalign=0, ellipsize=3, max_width_chars=26)
        self.artist.add_css_class("qs-when")
        texts.append(self.title)
        texts.append(self.artist)
        self.append(texts)
        self.buttons = {}
        for method, icon, tip in (("Previous", "media-skip-backward-symbolic", "Previous"),
                                  ("PlayPause", "media-playback-start-symbolic", "Play or pause"),
                                  ("Next", "media-skip-forward-symbolic", "Next")):
            button = Gtk.Button(icon_name=icon, tooltip_text=tip, valign=Gtk.Align.CENTER)
            button.add_css_class("qs-icon")
            button.connect("clicked", lambda _b, m=method: self.proxy.call(
                m, None, Gio.DBusCallFlags.NONE, 2000, None, None))
            self.append(button)
            self.buttons[method] = button

    def _get(self, name, default=None):
        value = self.proxy.get_cached_property(name)
        return default if value is None else value.unpack()

    def fill(self):
        meta = self._get("Metadata", {}) or {}
        title = meta.get("xesam:title") or ""
        artist = meta.get("xesam:artist") or []
        status = self._get("PlaybackStatus", "Stopped")
        self.set_visible(bool(title) and status != "Stopped" or status == "Playing")
        self.title.set_label(title or "Playing")
        self.artist.set_label(", ".join(artist) if isinstance(artist, list) else str(artist))
        self.artist.set_visible(bool(self.artist.get_label()))
        self.buttons["PlayPause"].set_icon_name(
            "media-playback-pause-symbolic" if status == "Playing"
            else "media-playback-start-symbolic")
        self.buttons["Previous"].set_sensitive(self._get("CanGoPrevious", False))
        self.buttons["Next"].set_sensitive(self._get("CanGoNext", False))
        url = meta.get("mpris:artUrl") or ""
        if url != self.art_url:
            self.art_url = url
            self.art.set_from_icon_name("audio-x-generic-symbolic")
            if url.startswith("file://"):
                self._paint(url, lambda: Gdk.Texture.new_from_file(Gio.File.new_for_uri(url)))
            elif url.startswith(("https://", "http://")):
                threading.Thread(target=self._fetch, args=(url,), daemon=True).start()
        self.changed()

    def _fetch(self, url):
        try:
            with urllib.request.urlopen(url, timeout=10) as answer:
                data = answer.read(BIGGEST)
        except (OSError, ValueError):
            return
        GLib.idle_add(self._paint, url, lambda: Gdk.Texture.new_from_bytes(GLib.Bytes.new(data)))

    def _paint(self, url, load):
        if url == self.art_url:  # (else the next song is on already)
            try:
                self.art.set_from_paintable(load())
            except GLib.Error:
                pass
