"""What GNOME's settings say about the look counts at once: light and dark, accent colour,
contrast, fonts, text size, fewer animations, the magnifier, night light."""
import os

from common import HOME, Gio, control, spawn

COLOR = "org.gnome.SettingsDaemon.Color"
THEME = os.path.join(HOME, "look", "zen-theme")
WORDS = {}
watched = {}


def look():
    spawn(THEME, "set", "auto")


def contrast():
    on = watched["a11y.interface"].get_boolean("high-contrast")
    control("filter " + ("contrast" if on else "off"))
    look()


def animations():
    on = watched["interface"].get_boolean("enable-animations") \
        and watched["a11y.interface"].get_string("reduced-motion") != "reduce"
    control(f"animations {int(on)}")


def lens():
    on = watched["a11y.applications"].get_boolean("screen-magnifier-enabled")
    control(f"lens {watched['a11y.magnifier'].get_double('mag-factor'):g}" if on else "lens off")


def night(_bus, _sender, _path, _interface, _signal, change):
    kelvin = change.unpack()[1].get("Temperature")
    if kelvin:
        control(f"night {kelvin}" if kelvin < 6500 else "night off")


FOLLOW = {
    "interface": {"color-scheme": look, "enable-animations": animations,
                  "monospace-font-name": look, "document-font-name": look,
                  "text-scaling-factor": look, "accent-color": look},
    "a11y.interface": {"high-contrast": contrast, "reduced-motion": animations},
    "a11y.applications": {"screen-magnifier-enabled": lens},
    "a11y.magnifier": {"mag-factor": lens},
}


def start(_shell):
    for schema, keys in FOLLOW.items():
        watched[schema] = Gio.Settings.new("org.gnome.desktop." + schema)
        for key, change in keys.items():
            watched[schema].connect("changed::" + key, lambda *_, change=change: change())
    look()  # light or dark may have been chosen in another desktop
    if watched["a11y.interface"].get_boolean("high-contrast"):
        control("filter contrast")
    animations()
    lens()
    # GNOME's own program knows the schedule, sunset, and how to fade; it ends with us
    Gio.bus_get_sync(Gio.BusType.SESSION, None).signal_subscribe(
        None, "org.freedesktop.DBus.Properties", "PropertiesChanged",
        "/" + COLOR.replace(".", "/"), COLOR, Gio.DBusSignalFlags.NONE, night)
    spawn("setpriv", "--pdeathsig", "TERM", "/usr/libexec/gsd-color")
