"""Small things the desktop service's parts share."""
import json
import os
import subprocess

import gi

gi.require_version("Gtk", "4.0")
gi.require_version("Gdk", "4.0")
from gi.repository import Gdk, Gio, GLib, Gtk  # noqa: E402

from bus import (LOCKED, RUNTIME, SESSION, Notice, call, control, hear,  # noqa: E402, F401
                 installed, known, notify, settings)

HERE = os.path.dirname(os.path.realpath(__file__))
HOME = os.path.dirname(HERE)
OPEN = os.path.join(HOME, "zen-open", "zen-open")
WINDOWS = os.path.join(RUNTIME, "zen-windows.json")

CSS = """
window.panel { background-color: #0a0a0a; color: #fafafa; border-radius: 24px; }
.panel-box { padding: 22px; animation: rise var(--move) var(--ease); }
.panel-title { font-size: 18px; font-weight: 600; color: #fafafa; }
.panel-name { font-size: 14px; font-weight: 500; color: #fafafa; }
.panel-text { font-size: 14px; color: #a3a3a3; }
.panel-error { font-size: 13px; color: #f87171; }
.panel entry { color: #fafafa; min-height: 40px; padding: 0 14px; font-size: 15px; border-radius: 12px; }
.panel check:checked { -gtk-icon-source: -gtk-icontheme("object-select-symbolic"); }
button.panel-button { background: var(--fill-hover); border: 1px solid transparent; border-radius: 9999px;
  box-shadow: none; color: #fafafa; min-height: 38px; padding: 0 20px; font-size: 14px;
  font-weight: 500; }
button.panel-button:hover, button.panel-button:focus-visible { background-color: var(--fill-press); }
button.panel-primary { background-color: #fafafa; color: #0a0a0a; font-weight: 600; }
button.panel-primary:hover, button.panel-primary:focus-visible { background-color: #e5e5e5; }
button.panel-danger { background-color: var(--rose); color: var(--on-pastel); font-weight: 600;
  border-color: color-mix(in srgb, var(--on-pastel) 55%, var(--rose)); }
button.panel-danger:hover, button.panel-danger:focus-visible { background-color: color-mix(in srgb, var(--rose) 85%, white); }
button.panel-item { background: transparent; border: none; box-shadow: none; border-radius: 10px;
  color: #fafafa; padding: 8px 12px; font-size: 14px; font-weight: 400; min-height: 0; }
button.panel-item:hover, button.panel-item:focus-visible { background-color: var(--fill-hover); }
button.panel-item:disabled { color: #737373; }
.panel-sep { margin: 5px 6px; }
"""


def windows():
    try:
        with open(WINDOWS) as file:
            return json.load(file)
    except (OSError, ValueError):
        return []


def app_windows():
    """Windows of apps: not Atrium's own (the bar, its orbs, boxes)."""
    return [w for w in windows() if w.get("kind") == "app"
            and (not (w.get("app_id") or "").startswith("dev.atrium.")
                 or w.get("app_id") == "dev.atrium.Note")]


def focused_window():
    return next((w for w in app_windows() if w.get("focused")), None)


def spawn(*command, env=None):
    env = dict(os.environ if env is None else env)
    env.pop("GDK_DEBUG", None)
    try:
        return subprocess.Popen(command, env=env, start_new_session=True,
                                stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                                stderr=subprocess.DEVNULL)
    except OSError as error:
        notify("Couldn't start it", str(error))
        return None


def open_app(name, *targets):
    return spawn(OPEN, name, *targets)


def output(*command, timeout=4):
    try:
        return subprocess.run(command, capture_output=True, text=True, timeout=timeout).stdout
    except (OSError, subprocess.SubprocessError):
        return ""


def bar(action, value=None):
    """Runs one of the top bar's actions (it draws volume, opens its menus). While the screen is
    locked nobody sees the bar: the lock panel draws volume and the like."""
    values = [GLib.Variant("s", value)] if value is not None else []
    name = "Lock" if action == "osd" and os.path.exists(LOCKED) else "Bar"
    call(SESSION, f"dev.atrium.{name}", f"/dev/atrium/{name}", "org.gtk.Actions", "Activate",
         GLib.Variant("(sava{sv})", (action, values, {})), flags=Gio.DBusCallFlags.NO_AUTO_START)


def osd(icon, text, level=None):
    """The small picture in the middle: a sign, a text and perhaps a bar (0-100)."""
    bar("osd", json.dumps({"icon": icon, "text": text,
                           **({} if level is None else {"level": level})}))


def app_row(name, icon, text=""):
    """An app in a list, perhaps with a line about it."""
    row = Gtk.Box(spacing=12)
    picture = Gtk.Image(pixel_size=32)
    picture.set_from_gicon(Gio.Icon.new_for_string(icon or "application-x-executable"))
    row.append(picture)
    texts = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, valign=Gtk.Align.CENTER)
    row.append(texts)
    for line, css in (name, "panel-name"), (text, "panel-text"):
        if line:
            label = Gtk.Label(label=line, xalign=0, wrap=True, max_width_chars=40)
            label.add_css_class(css)
            texts.append(label)
    return row


def fill(box, rows):
    """Puts these in the box instead of what it has; without any it is out of sight."""
    while child := box.get_first_child():
        box.remove(child)
    for row in rows:
        box.append(row)
    box.set_visible(box.get_first_child() is not None)


class Panel(Gtk.ApplicationWindow):
    """A small window in front of the user, closed by Escape."""

    def __init__(self, app, title, width=420, cancel=None):
        super().__init__(application=app, title=title)
        self.add_css_class("panel")
        self.set_decorated(False)
        self.set_resizable(False)
        self.set_default_size(width, -1)
        self.box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        self.box.add_css_class("panel-box")
        self.set_child(self.box)
        self.on_cancel = cancel
        keys = Gtk.EventControllerKey()
        keys.connect("key-pressed", self._key)
        self.add_controller(keys)
        self.connect("close-request", self._closing)

    def _closing(self, *_):
        if self.on_cancel:
            cancel, self.on_cancel = self.on_cancel, None
            cancel()
        return False

    def _key(self, _controller, keyval, _code, _state):
        if keyval == Gdk.KEY_Escape:
            self.close()
            return True
        return False

    def label(self, text, css="panel-text"):
        label = Gtk.Label(label=text, xalign=0, wrap=True, max_width_chars=48)
        label.add_css_class(css)
        self.box.append(label)
        return label

    def buttons(self, *specs):
        """(label, css, callback)..., right-aligned; returns the widgets."""
        row = Gtk.Box(spacing=8, halign=Gtk.Align.END, margin_top=4)
        made = []
        for text, css, callback in specs:
            button = Gtk.Button(label=text)
            button.add_css_class("panel-button")
            if css:
                button.add_css_class(css)
            button.connect("clicked", lambda _b, c=callback: c())
            row.append(button)
            made.append(button)
        self.box.append(row)
        return made
