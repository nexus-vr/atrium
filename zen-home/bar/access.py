"""The Control Center's Accessibility tab: the switches of GNOME's menu. They
write GNOME's own settings, which the parts of the desktop follow."""
from gi.repository import Gio

import rows

ICON = "org.gnome.Settings-accessibility-symbolic"
TEXT, LARGE = "text-scaling-factor", 1.25       # as GNOME's switch does it
SWITCHES = (
    ("High contrast", "a11y.interface", "high-contrast"),
    ("Zoom", "a11y.applications", "screen-magnifier-enabled"),
    ("Large text", "interface", TEXT),
    ("Screen reader", "a11y.applications", "screen-reader-enabled"),
    ("Screen keyboard", "a11y.applications", "screen-keyboard-enabled"),
    ("Visual alerts", "wm.preferences", "visual-bell"),
    ("Sticky keys", "a11y.keyboard", "stickykeys-enable"),
    ("Slow keys", "a11y.keyboard", "slowkeys-enable"),
    ("Bounce keys", "a11y.keyboard", "bouncekeys-enable"),
    ("Mouse keys", "a11y.keyboard", "mousekeys-enable"),
    ("Click by holding still", "a11y.mouse", "dwell-click-enabled"),
)


class Access(rows.Watched):
    def __init__(self):
        super().__init__()
        self.settings = {schema: Gio.Settings.new(f"org.gnome.desktop.{schema}")
                         for schema in {"a11y", *(schema for _name, schema, _key in SWITCHES)}}
        for settings in self.settings.values():
            settings.connect("changed", self.touch)

    def on(self):
        """The names of those that are on."""
        value = {(schema, key): self.settings[schema].get_value(key).unpack()
                 for _name, schema, key in SWITCHES}
        return [name for name, schema, key in SWITCHES
                if (value[schema, key] > 1 if key == TEXT else value[schema, key])]

    def switch(self, schema, key, on):
        if key != TEXT:
            self.settings[schema].set_boolean(key, on)
        elif on:
            self.settings[schema].set_double(key, LARGE)
        else:
            self.settings[schema].reset(key)

    def always(self):
        """Its sign stays on the bar."""
        return self.settings["a11y"].get_boolean("always-show-universal-access-status")


def page(bar, access):
    popover = bar._page("access", "Accessibility", ICON)
    box = bar._menu_box(popover, "Accessibility")
    switches = rows.Rows(lambda i: rows.SwitchRow(lambda on: access.switch(*SWITCHES[i][1:], on)))
    box.append(switches)
    for widget in bar._settings_row(popover, "Accessibility settings…", "universal-access"):
        box.append(widget)

    def fill(*_):
        on = access.on()
        switches.fill([(i, {"name": name, "on": name in on})
                       for i, (name, _schema, _key) in enumerate(SWITCHES)])
    access.connect("changed", fill)
    fill()
