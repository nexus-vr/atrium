"""Screenshots and screen recording (Print, Alt+Print, Shift+Print,
Ctrl+Shift+Alt+R), saved where GNOME saves them and put on the clipboard.

"What I see" is the headset's own picture (over USB); without a headset, the
monitor. A window's picture comes from Zen, at its full resolution. For a part
of either, the picture is taken first and you drag the area on it.
"""
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time

import cairo

import atrium_theme
import sounds
from common import (HOME, RUNTIME, WINDOWS, app_windows, Gdk, Gio, GLib, Gtk, Panel, control,
                    focused_window, notify, open_app, output, windows)
from gi.repository import GdkPixbuf, Graphene

sys.path.append(os.path.join(HOME, "portal"))
import who  # noqa: E402

QUEST_SHOTS = "/sdcard/Oculus/Screenshots"
CAST = os.path.join(HOME, "portal", "zen-cast")
CSS = """
button.tile { background: transparent; border: none; border-radius: 14px; padding: 8px;
  box-shadow: inset 0 0 0 1px var(--line); }
button.tile:hover, button.tile:focus-visible { background-color: var(--fill); }
button.tile:checked { background-color: var(--fill); box-shadow: inset 0 0 0 3px var(--sky), inset 0 0 0 4px var(--line-strong); }
button.tile:disabled { opacity: 0.4; }
.tile-picture { background-color: var(--fill); border-radius: 8px; }
.tile-title { font-size: 14px; font-weight: 500; color: #fafafa; }
.tile-about { font-size: 13px; font-weight: 400; color: #a3a3a3; }
.segments { background-color: var(--fill); border-radius: 13px; padding: 3px; }
button.segment { background: transparent; border: none; border-radius: 10px; box-shadow: none;
  color: #a3a3a3; font-size: 14px; font-weight: 500; min-height: 30px; padding: 0 16px; }
button.segment:hover { color: #fafafa; }
button.segment:checked { background-color: #0a0a0a; color: #fafafa; }
.still { border-radius: 8px; }
progressbar.panel-wait trough, progressbar.panel-wait progress { min-height: 6px; }
"""


def folder(kind):
    special = (GLib.UserDirectory.DIRECTORY_VIDEOS if kind == "Screencasts"
               else GLib.UserDirectory.DIRECTORY_PICTURES)
    path = os.path.join(GLib.get_user_special_dir(special) or os.path.expanduser("~"), kind)
    os.makedirs(path, exist_ok=True)
    return path


def new_path(kind, extension):
    stamp = time.strftime("%Y-%m-%d %H-%M-%S")
    name = "Screencast" if kind == "Screencasts" else "Screenshot"
    return os.path.join(folder(kind), f"{name} from {stamp}.{extension}")


def headset():
    return output("adb", "get-state").strip() == "device"


def shoot_view(path):
    """What the headset shows, else the monitor. Returns the file, or None."""
    if headset():
        def newest():
            return output("adb", "shell", "ls", "-t", QUEST_SHOTS).split("\n")[0].strip()
        before = newest()
        output("adb", "shell", "am", "startservice", "-n",
               "com.oculus.metacam/.capture.CaptureService", "-a", "TAKE_SCREENSHOT")
        for _ in range(16):
            time.sleep(0.5)
            now = newest()
            if now and now != before:
                time.sleep(0.8)  # let the file finish
                path = os.path.splitext(path)[0] + ".jpg"
                output("adb", "pull", f"{QUEST_SHOTS}/{now}", path, timeout=20)
                return path if os.path.exists(path) else None
    output("grim", path, timeout=10)
    return path if os.path.exists(path) else None


def shoot_window(wid, path):
    made = os.path.join(RUNTIME, f"zen-capture-{wid}.png")
    for stale in (made, made + ".failed"):
        if os.path.exists(stale):
            os.unlink(stale)
    control(f"capture {wid}")
    for _ in range(30):
        time.sleep(0.1)
        if os.path.exists(made):
            time.sleep(0.15)
            solid(made, path)
            os.unlink(made)
            return path
        if os.path.exists(made + ".failed"):
            os.unlink(made + ".failed")
            return None
    return None


def solid(picture, path):
    """Windows are see-through, which their pictures shouldn't be: laid over
    itself often enough, one is solid, and its round corners stay."""
    source = cairo.ImageSurface.create_from_png(picture)
    target = cairo.ImageSurface(cairo.FORMAT_ARGB32, source.get_width(), source.get_height())
    draw = cairo.Context(target)
    for _ in range(12):
        draw.set_source_surface(source)
        draw.paint()
    target.write_to_png(path)


def passing(shoot):
    """The picture that shoot(path) makes, without keeping the file; or None."""
    with tempfile.TemporaryDirectory(prefix="zen-picture-", dir=RUNTIME) as place:
        path = shoot(os.path.join(place, "picture.png"))
        try:
            return path and GdkPixbuf.Pixbuf.new_from_file(path)
        except GLib.Error:
            return None


def copy(path):
    """The picture on the clipboard. (wl-copy: Wayland takes nothing from a
    program without the keyboard; and apps want PNG.)"""
    try:
        if path.endswith(".png"):
            with open(path, "rb") as file:
                data = file.read()
        else:
            data = Gdk.Texture.new_from_filename(path).save_to_png_bytes().get_data()
        subprocess.run(["wl-copy", "--type", "image/png"], input=data, check=True, timeout=10,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        return True
    except (OSError, GLib.Error, subprocess.SubprocessError):
        return False


class Capture:
    """answer(path), or answer(None): how it ended, for an app that asked."""

    def __init__(self, app, answer=lambda _path: None):
        self.app, self.answer = app, answer
        self.recorders = set()
        self.panel = None

    # --- pictures -----------------------------------------------------------

    def view(self, delay=0):
        self._in_thread(lambda: (time.sleep(delay), shoot_view(new_path("Screenshots", "png")))[1])

    def window(self, wid=None, delay=0):
        if wid is None:
            focused = focused_window()
            if focused is None:
                notify("No window to capture", "Pick a window first.")
                return
            wid = focused["id"]
        self._in_thread(lambda: (time.sleep(delay),
                                 shoot_window(wid, new_path("Screenshots", "png")))[1])

    def _in_thread(self, work):
        def run():
            path = work()
            GLib.idle_add(self._done, path, path is not None and copy(path))
        threading.Thread(target=run, daemon=True).start()

    def _done(self, path, copied):
        if path is None:
            notify("Screenshot didn't work", "The picture couldn't be taken.")
        else:
            sounds.play("screen-capture")
            self.saved("Screenshot captured",
                       "You can paste it from the clipboard." if copied else "Saved.", path)
        self.answer(path)
        return False

    @staticmethod
    def saved(title, text, path):
        def picked(action):
            if action == "folder":
                Gio.bus_get_sync(Gio.BusType.SESSION, None).call(
                    "org.freedesktop.FileManager1", "/org/freedesktop/FileManager1",
                    "org.freedesktop.FileManager1", "ShowItems",
                    GLib.Variant("(ass)", ([Gio.File.new_for_path(path).get_uri()], "")),
                    None, Gio.DBusCallFlags.NONE, 5000, None, None)
            else:
                open_app(path)
        hints = {} if path.endswith((".mp4", ".webm")) \
            else {"image-path": GLib.Variant("s", path)}
        notify(title, text, "camera-photo-symbolic",
               (("default", "Open"), ("folder", "Show in Files")), picked, hints,
               app="Screenshot")

    # --- video --------------------------------------------------------------

    def record(self, what="view", part=()):
        """Films what the headset shows, a window or a part of it, until the word
        stop-sharing (parts/sharing.py) ends it."""
        path = new_path("Screencasts", "mp4" if what == "view" else "webm")
        cast = subprocess.Popen([CAST, "record", path, *map(str, (what, *part))],
                                stdin=subprocess.PIPE, stdout=subprocess.DEVNULL,
                                stderr=subprocess.PIPE, text=True)
        self.recorders.add(cast)  # (its end of the pipe stays open: it ends with us)

        def ended():
            error = cast.stderr.read().strip().split("\n")[-1]
            cast.wait()
            GLib.idle_add(filmed, error)

        def filmed(error):
            self.recorders.discard(cast)
            if os.path.exists(path) and os.path.getsize(path) > 1000:
                self.saved("Screencast recorded", "Saved in Videos.", path)
            else:
                notify("Recording didn't work", (error or "No picture came") + ".")
            return False
        threading.Thread(target=ended, daemon=True).start()

    # --- the panel (Print)

    def show(self, video=False, films=True):
        if self.panel is not None:
            self.panel.close()
            return
        self.panel = Chooser(self.app, "Screenshot", self._picked, self._cancelled,
                             video=video if films else None)
        self.panel.present()

    def _cancelled(self):
        self.panel = None
        self.answer(None)

    def _picked(self, what, video, part, delay):
        self.panel = None
        if not part:
            if video:
                self.record(what)
            elif what == "view":
                self.view(delay)
            else:
                self.window(what)
            return

        def cut(image, x, y, width, height):
            if video:
                self.record(what, (x, y, width, height))
                return
            path = new_path("Screenshots", "png")
            image.new_subpixbuf(x, y, width, height).savev(path, "png", [], [])
            self._in_thread(lambda: path)
        self._still(what, delay, "Record this part" if video else "Take this part", cut)

    def _still(self, what, delay, action, done):
        """Takes the picture and shows it: done(it, what was picked on it...)."""
        def work():
            time.sleep(delay)
            image = passing(shoot_view if what == "view"
                            else lambda path: shoot_window(what, path))
            GLib.idle_add(taken, image)

        def taken(image):
            if image is None:
                self._done(None, False)
            else:
                Still(self.app, image, action, lambda *part: done(image, *part),
                      self._cancelled).present()
            return False
        threading.Thread(target=work, daemon=True).start()

    def color(self):
        """answer((red, green, blue)), each from 0 to 1."""
        def picked(what, _video, _part, delay):
            self._still(what, delay, None, lambda image, x, y: self.answer(tuple(
                part / 255 for part in image.new_subpixbuf(x, y, 1, 1).get_pixels()[:3])))
        Chooser(self.app, "Pick a colour from", picked, self._cancelled, part=False).present()


def tile(title, about, icon=None, button=None):
    """A thing to pick, with a picture: (button, picture)."""
    column = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4)
    picture = (Gtk.Image(icon_name=icon, pixel_size=40) if icon
               else Gtk.Picture(content_fit=Gtk.ContentFit.CONTAIN))
    frame = Gtk.Overlay(child=Gtk.Box(width_request=196, height_request=112),
                        overflow=Gtk.Overflow.HIDDEN)
    frame.add_overlay(picture)
    frame.add_css_class("tile-picture")
    column.append(frame)
    for text, css in ((title, "tile-title"), (about, "tile-about")):
        label = Gtk.Label(label=text, xalign=0, wrap=True, wrap_mode=2, lines=2, ellipsize=3,
                          max_width_chars=24)
        label.add_css_class(css)
        column.append(label)
    button = button or Gtk.Button()
    button.set_child(column)
    button.add_css_class("tile")
    return button, picture


class Tiles(Gtk.ScrolledWindow):
    """Three in a row, and your windows with what they show."""

    def __init__(self):
        super().__init__(hscrollbar_policy=Gtk.PolicyType.NEVER, propagate_natural_height=True,
                         max_content_height=420)
        self.grid = Gtk.FlowBox(selection_mode=Gtk.SelectionMode.NONE, homogeneous=True,
                                min_children_per_line=3, max_children_per_line=3,
                                row_spacing=8, column_spacing=8, valign=Gtk.Align.START)
        self.set_child(self.grid)

    def windows(self, name_of, make):
        """One for each window: make(window) is its button."""
        for w in sorted(app_windows(), key=lambda w: -w.get("focused_at", 0)):
            if not w.get("minimized"):
                app = name_of(w["app_id"])
                button, picture = tile(w["title"] or app, app, button=make(w))
                self.grid.append(button)
                threading.Thread(target=self._shoot, args=(w["id"], picture), daemon=True).start()

    @staticmethod
    def _shoot(wid, picture):
        image = passing(lambda path: shoot_window(wid, path))
        if image:
            GLib.idle_add(picture.set_paintable, Gdk.Texture.new_for_pixbuf(image))


class Chooser(Panel):
    """What to take a picture or a film of: picked(what, video, part, delay).
    Without a choice of films if `video` is None."""

    def __init__(self, app, title, picked, cancel, video=None, part=True):
        super().__init__(app, "Screenshot", 700, cancel=cancel)
        self.picked = picked
        self.label(title, "panel-title")
        row = Gtk.Box(spacing=12)
        self.video = self._segments(row, ("Picture", "Video"), video) if video is not None else None
        self.part = self._segments(row, ("All of it", "A part"), False) if part else None
        if row.get_first_child():
            self.box.append(row)
        self.sound = self.label("A window's film has the sound of this PC, never your microphone.")
        tiles = Tiles()
        self.box.append(tiles)

        # (a panel needs a moment to leave the picture)
        def add(what, title, about, icon, delay=0.6):
            button, _picture = tile(title, about, icon)
            button.connect("clicked", lambda *_: self._take(what, delay))
            tiles.grid.append(button)
            return button
        self.view = add("view", "What I see", "The room, too", "video-display-symbolic")
        self.later = add("view", "In 5 seconds", "What I see then", "alarm-symbolic", 5)
        add("point", "The window I point at", "Hold still on it", "find-location-symbolic")

        def window(w):
            button = Gtk.Button()
            button.connect("clicked", lambda *_: self._take(w["id"], 0))
            return button
        tiles.windows(who.name_of, window)
        self._modes()

    def _segments(self, row, texts, second):
        """Two choices; returns the button of the second."""
        box = Gtk.Box()
        box.add_css_class("segments")
        first = None
        for text in texts:
            button = Gtk.ToggleButton(label=text, group=first)
            button.add_css_class("segment")
            first = first or button
            box.append(button)
        (button if second else first).set_active(True)
        button.connect("toggled", lambda *_: self._modes())
        row.append(box)
        return button

    def _on(self, button):
        return button is not None and button.get_active()

    def _modes(self):
        """A film of what you see is made in the headset, always whole and without sound."""
        self.sound.set_visible(self._on(self.video))
        self.view.set_sensitive(not (self._on(self.video) and self._on(self.part)))
        self.later.set_sensitive(not self._on(self.video))

    def _take(self, what, delay):
        cancel, self.on_cancel = self.on_cancel, None
        self.close()
        modes = self._on(self.video), self._on(self.part)
        if what == "point":
            Pointing(self.get_application(), lambda wid: self.picked(wid, *modes, 0),
                     cancel).present()
        else:
            self.picked(what, *modes, delay)


class Pointing(Panel):
    """The window your ray rests on for a moment: picked(its id)."""
    HOLD = 1.5  # seconds

    def __init__(self, app, picked, cancel):
        super().__init__(app, "Point at a window", 360, cancel=cancel)
        self.picked, self.on, self.since = picked, None, 0
        self.label("Point at a window", "panel-title")
        self.name = self.label("Hold still on it for a moment.")
        self.wait = Gtk.ProgressBar()
        self.wait.add_css_class("panel-wait")
        self.box.append(self.wait)
        self.buttons(("Cancel", "", self.close))
        self.monitor = Gio.File.new_for_path(WINDOWS).monitor_file(
            Gio.FileMonitorFlags.WATCH_MOVES, None)
        self.monitor.connect("changed", self._look)
        timer = GLib.timeout_add(50, self._tick)
        self.connect("close-request", lambda *_: GLib.source_remove(timer) and False)

    def _look(self, *_):
        window = next((w for w in windows() if w.get("pointed") and w.get("kind") == "app"), None)
        wid = window and window["id"]
        if wid != self.on:
            self.on, self.since = wid, time.monotonic()
            self.name.set_label((window["title"] or window["app_id"]) if window
                                else "Hold still on it for a moment.")

    def _tick(self):
        done = (time.monotonic() - self.since) / self.HOLD if self.on else 0
        self.wait.set_fraction(min(1, done))
        if done >= 1:
            self.on_cancel = None
            self.close()
            self.picked(self.on)
        return True  # (closing ends this)


class Around(Gtk.Widget):
    """What isn't in the part of a Still is darker."""

    def __init__(self, still):
        super().__init__(hexpand=True, vexpand=True)
        self.still = still

    def do_snapshot(self, snapshot):
        if self.still.part is None:
            return
        width, height = self.get_width(), self.get_height()
        x0, y0, x1, y1 = map(round, self.still.corners())

        def fill(x, y, to_x, to_y, color):
            snapshot.append_color(color, Graphene.Rect().init(x, y, to_x - x, to_y - y))
        dark, black, white = Gdk.RGBA(0, 0, 0, 0.55), Gdk.RGBA(0, 0, 0, 1), Gdk.RGBA(1, 1, 1, 1)
        for box in ((0, 0, width, y0), (0, y1, width, height), (0, y0, x0, y1),
                    (x1, y0, width, y1)):
            fill(*box, dark)
        for out, color in ((2, black), (1, white)):  # a white line in a black one
            fill(x0 - out, y0 - out, x1 + out, y0 + out - 1, color)
            fill(x0 - out, y1 - out + 1, x1 + out, y1 + out, color)
            fill(x0 - out, y0 - out, x0 + out - 1, y1 + out, color)
            fill(x1 - out + 1, y0 - out, x1 + out, y1 + out, color)


class Still(Panel):
    """A picture to drag an area on: done(x, y, width, height), in its own
    pixels. Without an `action` to press, a place on it: done(x, y)."""
    NEAR = 18  # pixels around an edge that take hold of it

    def __init__(self, app, image, action, done, cancel):
        super().__init__(app, "Part of the picture", cancel=cancel)
        self.done, self.color, self.part, self.held = done, action is None, None, ()
        picture = Gtk.Picture(paintable=Gdk.Texture.new_for_pixbuf(image), can_shrink=True)
        self.size = image.get_width(), image.get_height()
        self.scale = min(1, 1000 / self.size[0], 620 / self.size[1])
        self.shown = [max(1, round(n * self.scale)) for n in self.size]
        self.label("Pick a colour" if self.color else "Drag over the part you want", "panel-title")
        self.area = Around(self)
        over = Gtk.Overlay(child=picture, halign=Gtk.Align.CENTER)
        over.set_size_request(*self.shown)
        over.add_overlay(self.area)
        over.add_css_class("still")
        over.set_overflow(Gtk.Overflow.HIDDEN)
        self.box.append(over)
        self.about = self.label("Point at it and press." if self.color else self._size())
        drag = Gtk.GestureDrag()
        drag.connect("drag-begin", self._begin)
        drag.connect("drag-update", self._drag)
        drag.connect("drag-end", self._end)
        self.area.add_controller(drag)
        self.buttons(("Cancel", "", self.close),
                     *([] if self.color else [(action, "panel-primary", self._take)]))

    def pixels(self):
        """(x, y, width, height) of the part, in the picture's pixels."""
        if self.part is None:
            return 0, 0, *self.size
        x0, y0, x1, y1 = (round(at / self.scale) for at in self.corners())
        return x0, y0, x1 - x0, y1 - y0

    def corners(self):
        x0, x1 = sorted((self.part[0], self.part[2]))
        y0, y1 = sorted((self.part[1], self.part[3]))
        return x0, y0, x1, y1

    def _begin(self, _drag, x, y):
        if self.color:
            self.on_cancel = None
            self.close()
            self.done(*(min(int(at / self.scale), size - 1) for at, size in zip((x, y), self.size)))
            return
        if self.part:
            x0, y0, x1, y1 = self.part = list(self.corners())
            across, down = x0 - self.NEAR < x < x1 + self.NEAR, y0 - self.NEAR < y < y1 + self.NEAR
            self.held = [i for i, near in enumerate((
                down and abs(x - x0) < self.NEAR, across and abs(y - y0) < self.NEAR,
                down and abs(x - x1) < self.NEAR, across and abs(y - y1) < self.NEAR)) if near]
            if not self.held and x0 < x < x1 and y0 < y < y1:
                self.held = [0, 1, 2, 3]
        if not self.held or not self.part:
            self.part, self.held = [x, y, x, y], [2, 3]
        self.start = list(self.part)

    def _drag(self, _drag, dx, dy):
        width, height = self.shown
        if len(self.held) == 4:  # all of it moves, and stops at the picture's edges
            dx = max(-self.start[0], min(width - self.start[2], dx))
            dy = max(-self.start[1], min(height - self.start[3], dy))
        for i in self.held:
            self.part[i] = max(0, min((width, height)[i % 2], self.start[i] + (dx, dy)[i % 2]))
        self._changed()

    def _end(self, drag, dx, dy):
        if self.color:
            return
        self._drag(drag, dx, dy)  # where you let go
        if min(self.pixels()[2:]) < 4:  # a click: everything again
            self.part = None
        self._changed()

    def _size(self):
        return ("" if self.part else "All of it: ") + "{2} × {3}".format(*self.pixels())

    def _changed(self):
        if not self.color:
            self.about.set_label(self._size())
            self.area.queue_draw()

    def _take(self):
        self.on_cancel = None
        self.close()
        self.done(*self.pixels())

    def _key(self, controller, keyval, code, state):
        if keyval in (Gdk.KEY_Return, Gdk.KEY_KP_Enter) and not self.color:
            self._take()
            return True
        return super()._key(controller, keyval, code, state)
