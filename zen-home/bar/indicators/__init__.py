"""Signs on the bar, left of its status button. Every module in this folder
loads by itself: its create(bar) returns the widget. One that fails is logged
and left out. bar has the services: network, sound, bluetooth, power, privacy,
airplane, login, notifications; each says "changed"."""
import importlib
import pkgutil
import traceback

from gi.repository import Gio, Gtk

# in the Control Center, too: with a full bar they go, the last first
SPARE = ("vpn", "access", "airplane", "bluetooth", "power_mode")

CSS = """
.sign { padding: 0 7px; min-width: 22px; }
.sign label { font-size: 14px; font-weight: 600; }
.sign.warm image, .sign.warm label { color: #fb923c; }
.sign.red image, .sign.red label { color: #f87171;
  -gtk-icon-palette: success #f87171, warning #f87171, error #f87171; }
/*@chalk .sign.warm image, .sign.warm label { color: #c2410c; } @*/
"""


class Sign(Gtk.Button):
    """An icon that is there only while it has something to say."""

    def __init__(self, press, kind=""):
        """press: a function. kind: "warm" (somebody listens or looks) or "red"."""
        super().__init__(visible=False)
        for name in ("bar-button", "sign", kind):
            if name:
                self.add_css_class(name)
        box = Gtk.Box(spacing=6)
        self.icon, self.text = Gtk.Image(), Gtk.Label()
        box.append(self.icon)
        box.append(self.text)
        self.set_child(box)
        self.connect("clicked", lambda *_: press())

    def say(self, icon, tip, text=""):
        """tip: what it means; "" hides it. text: beside the icon."""
        self.set_visible(bool(tip))
        self.icon.set_from_gicon(Gio.ThemedIcon.new_with_default_fallbacks(icon))
        self.set_tooltip_text(tip)
        self.text.set_label(text)
        self.text.set_visible(bool(text))


def follow(service, show):
    """show() now and whenever the service has changed."""
    service.connect("changed", lambda *_: show())
    show()


def load(bar, box):
    """The boxes of the SPARE ones."""
    spare = {}
    for module in pkgutil.iter_modules(__path__):
        try:
            place = Gtk.Box()
            place.append(importlib.import_module(f"indicators.{module.name}").create(bar))
            box.append(place)
            if module.name in SPARE:
                spare[module.name] = place
        except Exception:  # noqa: BLE001 - the others still load
            print(f"zen-bar: left out indicators/{module.name}.py", flush=True)
            traceback.print_exc()
    return [spare[name] for name in SPARE if name in spare]
