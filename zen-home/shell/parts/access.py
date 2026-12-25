"""Accessibility: its shortcuts change GNOME's settings, which their parts follow (the screen
reader: GNOME's own helper in session/helpers.py)."""
from common import notify, settings

APPS = "org.gnome.desktop.a11y.applications"
SIZES = (0.75, 1.0, 1.25, 1.5, 2.0)


def switch(schema, key, name=None):
    there = settings(schema)
    there.set_boolean(key, not there.get_boolean(key))
    if name:
        notify(f"{name} {'on' if there.get_boolean(key) else 'off'}")


def text_size(way):
    interface = settings("org.gnome.desktop.interface")
    now = interface.get_double("text-scaling-factor")
    there = [s for s in SIZES if (s > now + .01 if way == "up" else s < now - .01)]
    if there:
        interface.set_double("text-scaling-factor", there[0] if way == "up" else there[-1])


def start(_shell):
    pass


WORDS = {
    "screenreader": lambda: switch(APPS, "screen-reader-enabled", "Screen reader"),
    "magnifier": lambda: switch(APPS, "screen-magnifier-enabled"),
    "screen-keyboard": lambda: switch(APPS, "screen-keyboard-enabled"),
    "contrast": lambda: switch("org.gnome.desktop.a11y.interface", "high-contrast"),
    "text-size": text_size,
}
