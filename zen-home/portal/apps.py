"""What apps may do besides their windows: go on when the last one is closed, start at login
(org.freedesktop.impl.portal.Background), and set the wallpaper (...portal.Wallpaper)."""
import os
import shlex

import gi

import who
from common import WINDOWS, Gdk, Gio, GLib, Gtk, Panel, windows
from service import Interface, Request

gi.require_version("GDesktopEnums", "3.0")
gi.require_version("GnomeBG", "4.0")
from gi.repository import GdkPixbuf, GDesktopEnums, GnomeBG  # noqa: E402

BACKGROUND, RUNNING, ACTIVE = range(3)
PICTURE = os.path.join(GLib.get_user_config_dir(), "background")  # where GNOME keeps it, too


def boxed(pid):
    """The app id Flatpak started that process as, or None."""
    info = GLib.KeyFile()
    try:
        info.load_from_file(f"/proc/{pid}/root/.flatpak-info", GLib.KeyFileFlags.NONE)
        return info.get_string("Application", "name")
    except GLib.Error:
        return None


class Background(Interface):
    NAME = "org.freedesktop.impl.portal.Background"
    METHODS = {"GetAppState": ("", "a{sv}"), "NotifyBackground": ("oss", "ua{sv}"),
               "EnableAutostart": ("sbasu", "b")}
    SIGNALS = {"RunningApplicationsChanged": ""}

    def __init__(self, bus, path, _app):
        super().__init__(bus, path)
        self.names, self.running = {}, set()
        self.monitor = Gio.File.new_for_path(WINDOWS).monitor_file(
            Gio.FileMonitorFlags.WATCH_MOVES, None)
        self.monitor.connect("changed", self._look)

    def states(self):
        """{app id: RUNNING or ACTIVE} of the apps with a window."""
        states = {}
        for window in windows():
            pid = window.get("pid")
            if pid not in self.names:
                self.names[pid] = boxed(pid)
            app_id = self.names[pid] or window.get("app_id")
            if app_id:
                states[app_id] = max(states.get(app_id, 0),
                                     ACTIVE if window.get("focused") else RUNNING)
        return states

    def _look(self, *_):
        running = set(self.states())
        if running != self.running:
            self.running = running
            self.emit("RunningApplicationsChanged")

    def GetAppState(self):
        return ({app_id: GLib.Variant("u", state) for app_id, state in self.states().items()},)

    def NotifyBackground(self, _handle, _app_id, _name):
        """As GNOME: it may, and you see it in the list of background apps; the switch
        is in Settings > Apps."""
        return 2, {"result": GLib.Variant("u", 1)}

    def EnableAutostart(self, app_id, on, command, flags):
        path = os.path.join(GLib.get_user_config_dir(), "autostart", app_id + ".desktop")
        if not on:
            if os.path.exists(path):
                os.remove(path)
            return (False,)
        app, entry = who.installed(app_id), GLib.KeyFile()
        for key, value in (("Type", "Application"), ("Name", who.name_of(app_id)),
                           ("Exec", shlex.join(command)), ("X-XDPG-Autostart", app_id),
                           ("X-Flatpak", app and app.get_string("X-Flatpak")),
                           ("DBusActivatable", "true" if flags & 1 else None)):
            if value:
                entry.set_string("Desktop Entry", key, value)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        return (entry.save_to_file(path),)


class Preview(Panel):
    """The picture as it would look. answer(True or False)."""

    def __init__(self, app, name, uri, answer):
        super().__init__(app, "Set background", 520, cancel=lambda: answer(False))
        self.label("Set as background?", "panel-title")
        self.label(f"{name} wants to change your wallpaper.")
        pixels = GdkPixbuf.Pixbuf.new(GdkPixbuf.Colorspace.RGB, False, 8, 960, 600)
        picture = GnomeBG.BG()
        picture.set_filename(Gio.File.new_for_uri(uri).get_path())
        picture.set_placement(GDesktopEnums.BackgroundStyle.ZOOM)
        picture.draw(pixels)
        frame = Gtk.Picture(paintable=Gdk.Texture.new_for_pixbuf(pixels), width_request=480,
                            height_request=300, overflow=Gtk.Overflow.HIDDEN)
        frame.add_css_class("still")
        self.box.append(frame)

        def yes():
            self.on_cancel = None
            self.close()
            answer(True)
        self.buttons(("Cancel", "", self.close), ("Set background", "panel-primary", yes))


class Wallpaper(Interface):
    NAME = "org.freedesktop.impl.portal.Wallpaper"
    METHODS = {"SetWallpaperURI": ("osssa{sv}", "u")}

    def __init__(self, bus, path, app):
        super().__init__(bus, path)
        self.app = app

    def SetWallpaperURI(self, handle, app_id, _parent, uri, options, call):
        if not options.get("show-preview"):  # xdg-desktop-portal has asked you
            call.reply(self.put(uri))
            return

        def answer(yes):
            request.remove()
            call.reply(self.put(uri) if yes else 1)
        panel = Preview(self.app, who.asks(self.bus, handle, app_id)[1], uri, answer)
        request = Request(self.bus, handle, panel.close)
        panel.present()

    @staticmethod
    def put(uri):
        """0: done, 2: it didn't work."""
        try:
            data = Gio.File.new_for_uri(uri).load_contents(None)[1]
            target = Gio.File.new_for_path(PICTURE)
            target.replace_contents(data, None, False, Gio.FileCreateFlags.REPLACE_DESTINATION,
                                    None)
        except GLib.Error as error:
            print(error, flush=True)
            return 2
        settings = Gio.Settings.new("org.gnome.desktop.background")
        for key in ("picture-uri", "picture-uri-dark"):
            settings.set_string(key, target.get_uri())
        settings.set_string("picture-options", "zoom")
        Gio.Settings.sync()
        return 0
