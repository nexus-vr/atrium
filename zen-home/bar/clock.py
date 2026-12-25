"""The time as you want it in Settings: 12 or 24 hours, seconds, weekday, date."""
from gi.repository import Gio

SETTINGS = Gio.Settings.new("org.gnome.desktop.interface")


def time(moment, seconds=False):
    seconds = ":%S" if seconds else ""
    return moment.format(f"%-I:%M{seconds} %p" if SETTINGS.get_string("clock-format") == "12h"
                         else f"%H:%M{seconds}")


def bar_time(moment):
    """(time, date) for the bar."""
    date = [part for key, part in (("clock-show-weekday", "%a"), ("clock-show-date", "%-d %b"))
            if SETTINGS.get_boolean(key)]
    return time(moment, SETTINGS.get_boolean("clock-show-seconds")), moment.format(" ".join(date))
