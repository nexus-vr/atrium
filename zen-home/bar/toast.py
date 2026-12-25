"""Small windows near where you look, wherever the bar is: a notification
(Toast), and volume, brightness and the like for a moment (Osd). Zen places
them by their app ids; they never take the keyboard."""
import os

import gi
from gi.repository import Gdk, Gio, GLib, Gtk

import apps

gi.require_version("GdkWayland", "4.0")
from gi.repository import GdkWayland  # noqa: E402

SECONDS, SECONDS_IN_A_ROW = 6, 3
TOO_SOON = 700     # milliseconds
OSD_SECONDS = 1.5
WIDTH = 440

CSS = """
window.toast { background-color: #1d1d1d; border: 1.5px solid #525252; border-radius: 24px; }
window.toast > * { animation: rise var(--move) var(--ease); }
.toast-box { padding: 16px; }
.toast-box image { -gtk-icon-palette: success #4ade80, warning #fbbf24, error #f87171; }
.toast-app { color: #a3a3a3; font-size: 14px; font-weight: 500; }
.toast-title { color: #fafafa; font-size: 18px; font-weight: 600; }
.toast-body { color: #d4d4d4; font-size: 16px; }
.toast-body link { color: #fafafa; text-decoration: underline; }
.toast-button { background-color: var(--fill-hover); background-image: none; border: 1px solid transparent;
  border-radius: 9999px; box-shadow: none; color: #fafafa; font-size: 15px; font-weight: 500;
  min-height: 38px; padding: 0 14px; }
.toast-button:hover, .toast-button:focus-visible { background-color: var(--fill-press); border-color: var(--line-strong); }
.toast-close { background: transparent; border: none; box-shadow: none; border-radius: 9999px;
  color: #a3a3a3; min-width: 36px; min-height: 36px; padding: 0; margin: -6px -8px 0 0; }
.toast-close:hover { background-color: var(--fill-hover); color: #fafafa; }
window.osd-box { background-color: #1d1d1d; border: 1.5px solid #525252; border-radius: 9999px; }
.osd-row { padding: 14px 24px; }
.osd-row image { color: #fafafa; -gtk-icon-size: 28px; }
.osd-text { color: #fafafa; font-size: 18px; font-weight: 600; }
.osd-level trough, .osd-level progress { min-height: 8px; border-radius: 9999px; border: none; }
.osd-level trough { min-width: 220px; background-color: transparent;
  background-image: radial-gradient(circle, var(--dot) 1.6px, transparent 2.1px); background-size: 10px 8px; }
.osd-level progress { background-color: #fafafa; }
"""


def set_picture(image, icon, info=None):
    """An icon name, a file, or an app's icon; hidden if there is none."""
    themed = icon and not icon.startswith("/") and Gtk.IconTheme.get_for_display(
        image.get_display()).has_icon(icon)
    if themed:
        image.set_from_icon_name(icon)
    elif icon and os.path.exists(icon):
        image.set_from_file(icon)
    elif info and info.get_icon():
        image.set_from_gicon(info.get_icon())
    image.set_visible(bool(themed or icon and os.path.exists(icon) or info and info.get_icon()))


def follow_link(_label, uri):
    app = apps.default_app(uri) if uri.startswith(("http:", "https:", "mailto:")) else None
    if app:
        apps.start(app, [uri])
    return True


class Floating(Gtk.Window):
    def __init__(self, app_id, title, css, child):
        super().__init__(title=title, decorated=False, resizable=False, child=child)
        self.add_css_class(css)
        self.add_css_class("raised")
        # (it can be told only now, and Zen asks when the first picture comes)
        self.connect_after("map", lambda w: GdkWayland.WaylandToplevel.set_application_id(
            w.get_surface(), app_id))


class Card(Gtk.Box):
    """A notification: app, title, text, picture and buttons."""

    def __init__(self, server, lines):
        super().__init__(orientation=Gtk.Orientation.VERTICAL, spacing=6)
        self.add_css_class("toast-box")
        self.set_size_request(WIDTH, -1)
        self.server, self.nid = server, None
        head = Gtk.Box(spacing=8)
        self.app_icon = Gtk.Image(pixel_size=18)
        self.app = Gtk.Label(xalign=0, hexpand=True, ellipsize=3)
        self.app.add_css_class("toast-app")
        close = Gtk.Button(icon_name="window-close-symbolic", tooltip_text="Dismiss",
                           focusable=False)
        close.add_css_class("toast-close")
        close.connect("clicked", lambda *_: server.dismiss(self.nid))
        for widget in (self.app_icon, self.app, close):
            head.append(widget)
        self.append(head)
        middle = Gtk.Box(spacing=14)
        self.picture = Gtk.Image(pixel_size=56, valign=Gtk.Align.START)
        middle.append(self.picture)
        texts = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=3, hexpand=True)
        self.title = Gtk.Label(xalign=0, wrap=True, wrap_mode=2, lines=2, ellipsize=3,
                               max_width_chars=10)
        self.title.add_css_class("toast-title")
        self.body = Gtk.Label(xalign=0, wrap=True, wrap_mode=2, lines=lines, ellipsize=3,
                              max_width_chars=10)
        self.body.add_css_class("toast-body")
        self.body.connect("activate-link", follow_link)
        texts.append(self.title)
        texts.append(self.body)
        middle.append(texts)
        self.append(middle)
        self.buttons = Gtk.Box(spacing=8, homogeneous=True, margin_top=6)
        self.append(self.buttons)
        press = Gtk.GestureClick()
        press.connect("released", self._pressed)
        self.add_controller(press)

    def fill(self, note):
        self.nid = note["id"]
        info = apps.info(note["desktop"] + ".desktop") if note["desktop"] else None
        set_picture(self.app_icon, "", info)
        self.app.set_label(note["app"] or "Notification")
        set_picture(self.picture, note["icon"])
        self.title.set_label(note["summary"])
        self.title.set_visible(bool(note["summary"]))
        self.body.set_markup(note["markup"])
        self.body.set_visible(bool(note["markup"]))
        while (old := self.buttons.get_first_child()) is not None:
            self.buttons.remove(old)
        for key, text in [a for a in note["actions"] if a[0] != "default" and a[1]][:3]:
            button = Gtk.Button(label=text)
            button.get_child().set_ellipsize(3)
            button.add_css_class("toast-button")
            button.connect("clicked", lambda _b, k=key: self.server.act(self.nid, k))
            self.buttons.append(button)
        self.buttons.set_visible(self.buttons.get_first_child() is not None)

    def _pressed(self, gesture, _n, x, y):
        widget = self.pick(x, y, Gtk.PickFlags.DEFAULT)
        while widget is not self and widget is not None:
            if isinstance(widget, Gtk.Button) or widget is self.body and self.body.get_current_uri():
                return
            widget = widget.get_parent()
        self.server.act(self.nid)


class Toast:
    """The notification that pops up. It waits while you point at it. Each has
    a window of its own: GTK would think the ray is still on it from the last."""

    def __init__(self, server):
        self.server, self.window, self.timer, self.seconds = server, None, 0, 0
        server.toast = self

    def show_note(self, note, more):
        # urgent ones wait to be seen
        self.seconds = 0 if note["urgency"] == 2 else note["seconds"] or (
            SECONDS_IN_A_ROW if more else SECONDS)
        if self.window is None:
            card = Card(self.server, 6)
            self.window = Floating("dev.atrium.Toast", "Notification", "toast", card)
            self.pointed = Gtk.EventControllerMotion()
            self.pointed.connect("enter", lambda *_: self._wait(0))
            self.pointed.connect("leave", lambda *_: self._wait(self.seconds))
            self.window.add_controller(self.pointed)
            # a click meant for the window behind it doesn't press it
            self.ready = GLib.get_monotonic_time() + TOO_SOON * 1000
            early = Gtk.GestureClick(button=0, propagation_phase=Gtk.PropagationPhase.CAPTURE)
            early.connect("pressed", self._early)
            self.window.add_controller(early)
        self.window.get_child().fill(note)
        self.window.set_visible(True)
        if not self.pointed.get_property("contains-pointer"):
            self._wait(self.seconds)

    def _early(self, gesture, *_):
        if GLib.get_monotonic_time() < self.ready:
            gesture.set_state(Gtk.EventSequenceState.CLAIMED)

    def hide_note(self):
        self._wait(0)
        self.window.destroy()
        self.window = None

    def _wait(self, seconds):
        if self.timer:
            GLib.source_remove(self.timer)
            self.timer = 0

        def over():
            self.timer = 0
            self.server.over()
            return False
        if seconds:
            self.timer = GLib.timeout_add(int(seconds * 1000), over)


class Notice(Floating):
    """One of them large and with the keyboard, for Super+N: Tab goes through
    the buttons, Enter presses, Escape puts it away."""

    def __init__(self, server, note):
        card = Card(server, 30)
        super().__init__("dev.atrium.Shell", "Notification, large", "toast", card)
        card.fill(note)
        first = Gtk.Button(label="Open")
        first.add_css_class("toast-button")
        first.connect("clicked", lambda *_: server.act(note["id"]))
        card.append(first)
        keys = Gtk.EventControllerKey()
        keys.connect("key-pressed", lambda _c, key, *_: key == Gdk.KEY_Escape
                     and (self.destroy() or True))
        self.add_controller(keys)
        self.connect("close-request", lambda *_: self.destroy())
        watch = server.connect("changed", lambda *_: server.find(note["id"]) is None
                               and self.destroy())
        self.connect("destroy", lambda *_: server.disconnect(watch))
        self.set_visible(True)
        (card.buttons.get_first_child() or first).grab_focus()


class Osd(Floating):
    """What a key just changed: a picture, a level, a few words."""

    def __init__(self):
        row = Gtk.Box(spacing=16)
        row.add_css_class("osd-row")
        super().__init__("dev.atrium.Osd", "Level", "osd-box", row)
        self.icon, self.timer = Gtk.Image(), 0
        self.level = Gtk.ProgressBar(valign=Gtk.Align.CENTER)
        self.level.add_css_class("osd-level")
        self.text = Gtk.Label(ellipsize=3, max_width_chars=32)
        self.text.add_css_class("osd-text")
        for widget in (self.icon, self.level, self.text):
            row.append(widget)

    def say(self, icon, text="", level=None):
        """level: percent."""
        self.icon.set_from_gicon(Gio.ThemedIcon.new_with_default_fallbacks(icon))
        self.text.set_label(text)
        self.text.set_visible(bool(text))
        # (a number changes its width: the window would jump about)
        self.text.set_width_chars(5 if level is not None and len(text) < 5 else -1)
        self.level.set_visible(level is not None)
        self.level.set_fraction(max(0, min(100, level or 0)) / 100)
        self.set_visible(True)
        if self.timer:
            GLib.source_remove(self.timer)

        def over():
            self.timer = 0
            self.set_visible(False)
            return False
        self.timer = GLib.timeout_add(int(OSD_SECONDS * 1000), over)
