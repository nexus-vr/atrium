"""Rows for the Control Center's lists. They stay the same widgets while the
list changes: one replaced while it is pressed would lose the click."""
from gi.repository import Gio, GLib, GObject, Gtk

CSS = """
.switch-row { border-radius: 10px; }
.switch-row:hover { background-color: var(--fill); }
.row-detail { color: #a3a3a3; font-size: 13px; }
.row-end { background: transparent; border: none; box-shadow: none; border-radius: 9999px; color: #a3a3a3;
  min-height: 28px; min-width: 28px; padding: 0; }
.row-end:hover { background-color: var(--fill-hover); color: #fafafa; }
"""


class Watched(GObject.Object):
    """Something the bar shows. Says "changed" soon after it did, once for
    many changes in a row."""

    __gsignals__ = {"changed": (GObject.SignalFlags.RUN_FIRST, None, ())}

    def __init__(self):
        super().__init__()
        self._soon = 0

    def touch(self, *_):
        def say():
            self._soon = 0
            self.emit("changed")
            return False
        self._soon = self._soon or GLib.timeout_add(30, say)


def show_icon(image, name):
    """By name, or the nearest there is ("audio-headset-bluetooth": a headset)."""
    image.set_visible(bool(name))
    if name:
        image.set_from_gicon(Gio.ThemedIcon.new_with_default_fallbacks(name))


def _face(box, name_chars):
    icon = Gtk.Image()
    name = Gtk.Label(xalign=0, hexpand=True, ellipsize=3, max_width_chars=name_chars)
    detail = Gtk.Label(xalign=1)
    detail.add_css_class("row-detail")
    for widget in (icon, name, detail):
        box.append(widget)
    return icon, name, detail


class Row(Gtk.Button):
    """An icon, a name and what there is to say about it. Press does it."""

    def __init__(self, press):
        super().__init__()
        self.add_css_class("menu-item")
        box = Gtk.Box(spacing=10)
        self.icon, self.name, self.detail = _face(box, 24)
        self.mark = Gtk.Image()
        box.append(self.mark)
        self.set_child(box)
        self.connect("clicked", lambda *_: press())

    def fill(self, name, icon="", detail="", mark="", on=False, tip=None):
        """mark: an icon at the end. on: this is the one in use."""
        self.name.set_label(name)
        show_icon(self.icon, icon)
        self.detail.set_label(detail)
        self.detail.set_visible(bool(detail))
        mark = mark or ("object-select-symbolic" if on else "")
        show_icon(self.mark, mark)
        (self.add_css_class if on else self.remove_css_class)("current")
        self.set_tooltip_text(tip)


class SwitchRow(Gtk.Box):
    """A name with a switch; a press on the name moves it, too. change(on) is
    called when it has moved."""

    def __init__(self, change):
        super().__init__(spacing=10)
        self.add_css_class("qs-row")
        self.add_css_class("switch-row")
        self.icon, self.name, self.detail = _face(self, 24)
        self.name.add_css_class("qs-text")
        self.switch = Gtk.Switch(valign=Gtk.Align.CENTER)
        self.moved = self.switch.connect("notify::active", lambda s, _p: change(s.get_active()))
        self.append(self.switch)
        press = Gtk.GestureClick()
        press.connect("released", lambda *_: self.switch.activate())
        self.add_controller(press)

    def fill(self, name, icon="", detail="", on=False, able=True):
        self.name.set_label(name)
        show_icon(self.icon, icon)
        self.detail.set_label(detail)
        self.detail.set_visible(bool(detail))
        self.switch.set_sensitive(able)
        set_switch(self.switch, self.moved, on)


def set_switch(switch, handler, on):
    """Shows a state without telling it was moved. (Setting what it already
    says would undo a press that is just sliding over.)"""
    if switch.get_active() != on:
        with switch.handler_block(handler):
            switch.set_active(on)


class Slider(Gtk.Box):
    """A picture or button, and a slider. change(value) is called when you
    move it."""

    def __init__(self, face, tip, change):
        super().__init__(spacing=8)
        self.face = face
        face.add_css_class("qs-icon")
        self.scale = Gtk.Scale.new_with_range(Gtk.Orientation.HORIZONTAL, 0, 100, 1)
        self.scale.set_draw_value(False)
        self.scale.set_hexpand(True)
        self.scale.set_tooltip_text(tip)
        self.moved = self.scale.connect("value-changed", lambda s: change(round(s.get_value())))
        self.append(face)
        self.append(self.scale)

    def fill(self, level, most=100):
        """level: None if there is nothing to set. While you drag, it's yours."""
        if self.scale.has_css_class("dragging"):
            return
        self.set_sensitive(level is not None)
        with self.scale.handler_block(self.moved):
            self.scale.set_range(0, most)
            self.scale.set_value(level or 0)


class Kept(Gtk.Box):
    """Widgets in a row or column that stay the same while the list changes.
    make(key) builds a new one."""

    def __init__(self, make, **box):
        super().__init__(**box)
        self.make, self.kept = make, {}

    def fill(self, items):
        """items: [(key, what the widget's fill() takes)] in order."""
        old, self.kept, last = self.kept, {}, None
        for key, values in items:
            widget = old.pop(key, None)
            if widget is None:
                widget = self.make(key)
                self.insert_child_after(widget, last)
            else:
                self.reorder_child_after(widget, last)
            widget.fill(**values)
            self.kept[key] = last = widget
        for widget in old.values():
            self.remove(widget)


class Rows(Kept):
    def __init__(self, make):
        super().__init__(make, orientation=Gtk.Orientation.VERTICAL, spacing=2)
        self.note = Gtk.Label(xalign=0, visible=False)
        self.note.add_css_class("qs-note")
        self.append(self.note)

    def fill(self, items, note=""):
        """note: said when there are none."""
        super().fill(items)
        self.note.set_label(note)
        self.note.set_visible(bool(note) and not items)
