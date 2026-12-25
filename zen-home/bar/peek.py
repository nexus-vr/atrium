"""Small pictures of an app's windows above its icon, while you point at it:
press one to go there, its corner to close it."""
import json
import mmap
import os
import socket

from gi.repository import Gdk, GdkPixbuf, GLib, Gtk

import apps

WIDTH, HEIGHT, IN_A_ROW = 216, 136, 4
SOON, NEXT, LATER = 450, 120, 350   # milliseconds: to open, to another app's, to close

CSS = """
.peek { padding: 4px; }
.peek-window { background: transparent; border: 1px solid transparent; border-radius: 14px;
  box-shadow: none; padding: 6px; }
.peek-window:hover { background-color: var(--fill-hover); }
.peek-picture { background-color: var(--fill); border-radius: 8px; }
.peek-title { color: #fafafa; font-size: 13px; font-weight: 500; margin-top: 6px; }
.peek-close { background-color: #262626; background-image: none; border: 1px solid #525252;
  border-radius: 9999px; box-shadow: none; color: #fafafa; min-width: 32px; min-height: 32px;
  padding: 0; margin: 10px; }
.peek-close:hover { background-color: #fafafa; color: #0a0a0a; }
"""


def ask_picture(window, done):
    """done(texture) when Zen has sent a window's picture (zen-frames)."""
    zen = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET | socket.SOCK_NONBLOCK)
    try:
        zen.connect(os.path.join(apps.RUNTIME, "zen-frames"))
        zen.send(f"window {window}".encode())
    except OSError:
        return  # (a Zen without it)

    def ready(*_):
        with zen:
            text, files, _flags, _from = socket.recv_fds(zen, 4096, 1)
            for file in files:
                about = json.loads(text)
                width, height = about["width"], about["height"]
                with mmap.mmap(file, 0, prot=mmap.PROT_READ) as pixels:
                    big = GLib.Bytes.new(pixels[:])
                os.close(file)
                small = min(1, 2 * WIDTH / width, 2 * HEIGHT / height)
                picture = GdkPixbuf.Pixbuf.new_from_bytes(
                    big, GdkPixbuf.Colorspace.RGB, True, 8, width, height, width * 4).scale_simple(
                        max(1, int(width * small)), max(1, int(height * small)),
                        GdkPixbuf.InterpType.BILINEAR)
                done(Gdk.MemoryTexture.new(
                    picture.get_width(), picture.get_height(),
                    Gdk.MemoryFormat.R8G8B8A8_PREMULTIPLIED, picture.read_pixel_bytes(),
                    picture.get_rowstride()))
        return False
    GLib.io_add_watch(zen.fileno(), GLib.PRIORITY_DEFAULT, GLib.IOCondition.IN, ready)


class Peek(Gtk.Popover):
    def __init__(self, dock):
        super().__init__(autohide=False, has_arrow=False)
        self.dock, self.timer, self.app_id, self.shown = dock, 0, None, []
        dock.clear_view(self)
        self.set_parent(dock)
        self.watch(self, lambda: self.app_id)

    def watch(self, widget, app_id):
        """Pointing at widget is pointing at that app."""
        motion = Gtk.EventControllerMotion()
        motion.connect("enter", lambda *_: self._point(app_id()))
        motion.connect("leave", lambda *_: self._point(None))
        widget.add_controller(motion)

    def _point(self, app_id):
        self._stop()
        wait = LATER if app_id is None else NEXT if self.app_id else SOON

        def over():
            self.timer = 0
            if app_id != self.app_id:
                self._open(app_id)
            return False
        self.timer = GLib.timeout_add(wait, over)

    def _stop(self):
        if self.timer:
            GLib.source_remove(self.timer)
            self.timer = 0

    def close(self):
        self._stop()
        self.app_id, self.shown = None, []
        self.popdown()

    def refresh(self):
        """The windows have changed."""
        if self.app_id and [w["id"] for w in self.dock.windows_of(self.app_id)] != self.shown:
            self._open(self.app_id)

    def _open(self, app_id):
        windows = self.dock.windows_of(app_id) if app_id else []
        self.close()
        # one: the icon itself goes there; and none over an open menu
        if len(windows) < 2 or self.get_root().open_menus - {self}:
            return
        self.app_id, self.shown = app_id, [w["id"] for w in windows]
        grid = Gtk.Grid(row_spacing=4, column_spacing=4)
        grid.add_css_class("peek")
        for i, window in enumerate(windows[:2 * IN_A_ROW]):
            grid.attach(self._card(window), i % IN_A_ROW, i // IN_A_ROW, 1, 1)
        self.set_child(grid)
        self.set_pointing_to(self.dock.spot(app_id))
        self.set_offset(0, -8 if self.get_position() == Gtk.PositionType.TOP else 8)  # off the bar
        self.popup()

    def _card(self, window):
        icon = apps.of_window(window.get("app_id") or "")
        waiting = Gtk.Image(pixel_size=48, gicon=icon.get_icon() if icon else None,
                            width_request=WIDTH, height_request=HEIGHT)
        waiting.add_css_class("peek-picture")
        picture = Gtk.Overlay(child=waiting)
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        box.append(picture)
        title = Gtk.Label(label=window.get("title") or "Window", ellipsize=3, max_width_chars=1,
                          hexpand=True)
        title.add_css_class("peek-title")
        box.append(title)
        card = Gtk.Button(child=box)
        card.add_css_class("peek-window")
        card.connect("clicked", lambda *_: (self.close(), self.dock.send(f"focus {window['id']}")))

        def arrived(texture):  # (laid over it: the menu keeps its size)
            waiting.clear()
            picture.add_overlay(Gtk.Picture(paintable=texture,
                                            content_fit=Gtk.ContentFit.SCALE_DOWN))
        ask_picture(window["id"], arrived)
        close = Gtk.Button(icon_name="window-close-symbolic", halign=Gtk.Align.END,
                           valign=Gtk.Align.START, tooltip_text="Close this window")
        close.add_css_class("peek-close")
        close.connect("clicked", lambda *_: self.dock.send(f"close {window['id']}"))
        over = Gtk.Overlay(child=card)
        over.add_overlay(close)
        return over
