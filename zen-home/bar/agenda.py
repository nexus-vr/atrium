"""Under the calendar: the day's events (from GNOME Calendar and online
accounts, through GNOME's own calendar server), which open in Calendar, and
world clocks."""
from gi.repository import Gio, GLib, Gtk

import app_menu
import apps
import clock

MOST = 6
SERVER = "org.gnome.Shell.CalendarServer"
PATH = "/org/gnome/Shell/CalendarServer"
CSS = """
.agenda-item { background: transparent; border: none; border-radius: 10px; box-shadow: none;
  padding: 2px 0; min-height: 0; }
.agenda-item:hover { background-color: var(--fill-hover); }
"""


class Agenda(Gtk.Box):
    def __init__(self, calendar):
        super().__init__(orientation=Gtk.Orientation.VERTICAL, spacing=2)
        self.calendar, self.events, self.proxy, self.month = calendar, {}, None, None
        self.title = Gtk.Label(xalign=0)
        self.title.add_css_class("qs-title")
        self.append(self._opens(self.title))
        self.list = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=2)
        self.append(self.list)
        self.clocks = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=2)
        self.append(self.clocks)
        calendar.connect("day-selected", lambda *_: self.show_day())
        for signal in ("next-month", "prev-month", "next-year", "prev-year"):
            calendar.connect(signal, lambda *_: self.load())

    def open(self):
        """The popover opened: events and clocks as they are now."""
        self._fill_clocks()
        self.show_day()
        if self.proxy is not None:
            self.load(True)
            return

        def ready(_source, result):
            try:
                self.proxy = Gio.DBusProxy.new_for_bus_finish(result)
            except GLib.Error:
                return
            self.proxy.connect("g-signal", self._signal)
            self.load(True)
        Gio.DBusProxy.new_for_bus(Gio.BusType.SESSION, Gio.DBusProxyFlags.NONE, None, SERVER,
                                  PATH, SERVER, None, ready)

    def load(self, again=False):
        day = self.calendar.get_date()
        month = (day.get_year(), day.get_month())
        if self.proxy is None or (month == self.month and not again):
            return
        self.month = month
        start = GLib.DateTime.new_local(month[0], month[1], 1, 0, 0, 0)
        end = start.add_months(1)
        self.proxy.call("SetTimeRange", GLib.Variant(
            "(xxb)", (start.add_days(-7).to_unix(), end.add_days(7).to_unix(), again)),
            Gio.DBusCallFlags.NONE, 5000, None, None)

    def _signal(self, _proxy, _sender, signal, params):
        if signal == "EventsAddedOrUpdated":
            for uid, summary, start, end, _extra in params.unpack()[0]:
                self.events[uid] = (start, end, summary)
        elif signal == "EventsRemoved":
            for uid in params.unpack()[0]:
                self.events.pop(uid, None)
        else:
            return
        self._mark()
        self.show_day()

    def _on(self, day):
        """The events of a GLib.DateTime's day, all-day ones first."""
        start = GLib.DateTime.new_local(day.get_year(), day.get_month(),
                                        day.get_day_of_month(), 0, 0, 0)
        first, last = start.to_unix(), start.add_days(1).to_unix()
        return sorted((s, e, t) for s, e, t in self.events.values()
                      if s < last and max(e, s + 1) > first), first, last

    def _mark(self):
        day = self.calendar.get_date()
        self.calendar.clear_marks()
        for n in range(1, 32):
            try:
                date = GLib.DateTime.new_local(day.get_year(), day.get_month(), n, 0, 0, 0)
            except TypeError:  # no such day this month
                continue
            if date and self._on(date)[0]:
                self.calendar.mark_day(n)

    @staticmethod
    def _clear(box):
        while (child := box.get_first_child()) is not None:
            box.remove(child)

    def _opens(self, child):
        """A press on it shows the chosen day in Calendar."""
        def pressed(*_):
            self.get_ancestor(Gtk.Popover).popdown()
            app = Gio.AppInfo.get_default_for_type("text/calendar", False)
            app = apps.info(app.get_id() if app else "org.gnome.Calendar.desktop")
            day = self.calendar.get_date().format("--date=%Y-%m-%d")
            app_menu.launch(app, options=[day] if app and "gnome.Calendar" in app.get_id() else [])
        button = Gtk.Button(child=child, tooltip_text="Open Calendar")
        button.add_css_class("agenda-item")
        button.connect("clicked", pressed)
        return button

    @staticmethod
    def _row(left, right):
        row = Gtk.Box(spacing=12)
        row.add_css_class("qs-row")
        a = Gtk.Label(label=left, xalign=0)
        a.add_css_class("qs-when")
        a.set_width_chars(8)
        b = Gtk.Label(label=right, xalign=0, hexpand=True, ellipsize=3, max_width_chars=28)
        b.add_css_class("qs-text")
        row.append(a)
        row.append(b)
        return row

    def show_day(self):
        day = self.calendar.get_date()
        today = GLib.DateTime.new_now_local()
        same = (day.get_year(), day.get_day_of_year()) == (today.get_year(), today.get_day_of_year())
        self.title.set_label("Today" if same else day.format("%A, %-d %B"))
        self._clear(self.list)
        found, first, last = self._on(day)
        for start, end, summary in found[:MOST]:
            when = ("All day" if start <= first and end >= last
                    else clock.time(GLib.DateTime.new_from_unix_local(start)))
            self.list.append(self._opens(self._row(when, summary or "Busy")))
        if len(found) > MOST:
            self.list.append(self._opens(self._row("", f"{len(found) - MOST} more")))
        if not found:
            note = Gtk.Label(label="No events", xalign=0)
            note.add_css_class("qs-note")
            self.list.append(note)

    def _fill_clocks(self):
        """The cities added in GNOME Clocks."""
        self._clear(self.clocks)
        source = Gio.SettingsSchemaSource.get_default()
        if not source.lookup("org.gnome.clocks", True):
            return
        cities = Gio.Settings.new("org.gnome.clocks").get_value("world-clocks").unpack()
        if not cities:
            return
        try:
            import gi
            gi.require_version("GWeather", "4.0")
            from gi.repository import GWeather
        except (ImportError, ValueError):
            return
        title = Gtk.Label(label="World clocks", xalign=0)
        title.add_css_class("qs-title")
        world = GWeather.Location.get_world()
        self.clocks.append(title)
        raw = Gio.Settings.new("org.gnome.clocks").get_value("world-clocks")
        for i in range(raw.n_children()):
            location = raw.get_child_value(i).lookup_value("location", None)
            place = world.deserialize(location) if location and world else None
            zone = place.get_timezone() if place else None
            if zone:
                self.clocks.append(self._row(clock.time(GLib.DateTime.new_now(zone)),
                                             place.get_city_name() or place.get_name()))
