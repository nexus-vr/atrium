"""The apps on the bar, as on Ubuntu's dock: pinned ones (the same list as
GNOME's) and whatever is running, one button per app; then the drives and the
wastebasket.

Click: open it, or bring its window to you; again, its next window. Point at
it for a moment: pictures of its windows. Right click: its windows, its own
actions (New Window, New Private Window...), pin or unpin, quit. Middle click:
a new window. Drag it to another place, or an app from the launcher to pin it;
drop files on an app to open them with it. Apps can show a count or progress
on their button (the Unity launcher protocol Ubuntu's dock uses).
"""
import json

from gi.repository import Gdk, Gio, GLib, GObject, Gtk

import app_menu
import apps
import drives
import icon
import peek
import rows

SMALLEST, BIGGEST = 22, 48      # an app's picture; the bar grows with it
LEAST, FEWEST = 5, 2            # apps on a full bar, and on one that is too full
SIZE = "dash-max-icon-size"
CSS = icon.CSS + peek.CSS + """
.app-more { font-size: 13px; color: #a3a3a3; padding: 0 6px; min-width: 26px; }
.menu-text { color: #a3a3a3; font-size: 14px; padding: 8px 10px; }
"""


class Dock(Gtk.Box):
    def __init__(self, send_control, clear_view, used):
        """clear_view: prepares a menu. used: gives the keyboard back."""
        super().__init__(spacing=2)
        self.send, self.clear_view, self.used = send_control, clear_view, used
        self.server = None      # the notifications
        self.windows, self.shown, self.entries, self.last_focus = [], None, [], None
        self.numbers_go = 0
        self.badges, self.ready = {}, {}    # app id -> what it says; window -> its notification
        self.room = 0           # pixels; the bar says how many
        self.apps = rows.Kept(self._icon, spacing=2)
        self.more = Gtk.Button(tooltip_text="All windows", visible=False)
        self.more.add_css_class("bar-button")
        self.more.add_css_class("app-more")
        self.more.connect("clicked", lambda *_: self.send("overview on"))
        self.drives = drives.Drives(self)
        for part in (self.apps, self.more, self.drives):
            self.append(part)
        self.peek = peek.Peek(self)
        self.marked = None      # the icon under what is dragged
        drop = Gtk.DropTarget(actions=Gdk.DragAction.COPY | Gdk.DragAction.MOVE)
        drop.set_gtypes([Gdk.FileList, GObject.TYPE_STRING])
        drop.connect("motion", self._aim)
        drop.connect("leave", lambda *_: self._mark(None))
        drop.connect("drop", self._dropped)
        self.apps.add_controller(drop)
        if app_menu.PINS:
            app_menu.PINS.connect("changed::favorite-apps", lambda *_: self.fill(True))
        if drives.SETTINGS:
            drives.SETTINGS.connect(f"changed::{SIZE}", lambda *_: (self.fill(True), self.drives.look()))
        Gio.AppInfoMonitor.get().connect("changed", lambda *_: self.fill(True))
        self.watched = {}
        try:
            bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
        except GLib.Error:
            return
        bus.signal_subscribe(None, "com.canonical.Unity.LauncherEntry", "Update", None, None,
                             Gio.DBusSignalFlags.NONE, self._badge)
        # (apps look for it before they send any)
        Gio.bus_own_name_on_connection(bus, "com.canonical.Unity", Gio.BusNameOwnerFlags.NONE,
                                       None, None)

    @property
    def size(self):
        """GNOME's icon size, if you have chosen one."""
        chosen = drives.SETTINGS and drives.SETTINGS.get_user_value(SIZE)
        return max(SMALLEST, min(chosen.unpack(), BIGGEST)) if chosen else SMALLEST

    def _step(self):
        """An icon with what is around it, and the space to the next."""
        return max(30, self.size) + 12

    def needs(self):
        """The least room, in pixels."""
        return LEAST * self._step() + self._drives_width()

    def _drives_width(self):
        return self.drives.measure(Gtk.Orientation.HORIZONTAL, -1)[0]

    # --- what to show -----------------------------------------------------------

    def update(self, windows):
        """windows: the apps'. The one with the keyboard is remembered: a
        click on the bar takes the keyboard away from it."""
        self.windows = windows
        self.last_focus = next((w["id"] for w in windows if w.get("focused")), self.last_focus)
        self._say_ready()
        self.fill()

    def _collect(self):
        """[(app id with .desktop, app info or None, its windows)], pinned first."""
        entries, by_id = [], {}
        for app_id in app_menu.pinned():
            info = apps.info(app_id)
            if info and apps.allowed(info):
                by_id[app_id] = (app_id, info, [])
                entries.append(by_id[app_id])
        for window in self.windows:
            info = apps.of_window(window.get("app_id") or "")
            app_id = info.get_id() if info else window.get("app_id") or "?"
            if app_id not in by_id:
                by_id[app_id] = (app_id, info, [])
                entries.append(by_id[app_id])
            by_id[app_id][2].append(window)
        return entries

    def fill(self, again=False):
        entries, size = self._collect(), self.size
        most = max(FEWEST, (self.room - self._drives_width()) // self._step()) if self.room else LEAST
        key = json.dumps([most, [[a, [(w["id"], w.get("focused"), w.get("minimized"),
                                       w.get("attention")) for w in ws], self.badges.get(a)]
                                 for a, _i, ws in entries]])
        if key == self.shown and not again:
            return
        self.shown, self.entries = key, entries
        # running apps are never left out: pinned ones that aren't open go first
        spare = [e for e in reversed(entries) if not e[2]][:max(0, len(entries) - most)]
        entries = [e for e in entries if not any(e is s for s in spare)]
        left = len(entries) - most
        if left > 0:
            left += 1   # (its number needs a place, too)
            entries = entries[:-left]
        self.apps.fill([(app_id, {
            "name": info.get_display_name() if info else app_id,
            "icon": info.get_icon() if info else None, "size": size, "windows": windows,
            **self._says(app_id, windows)}) for app_id, info, windows in entries])
        self.more.set_label(f"+{left}")
        self.more.set_visible(left > 0)
        self.peek.refresh()

    def _says(self, app_id, windows):
        said = self.badges.get(app_id, {})
        return {"count": said.get("count", 0) if said.get("count-visible", True) else 0,
                "progress": said.get("progress", 0.0) if said.get("progress-visible") else None,
                "wanted": bool(said.get("urgent") or any(w.get("attention") for w in windows))}

    def _icon(self, app_id):
        button = icon.Icon(lambda: (self.peek.close(), self.activate_app(app_id)),
                           lambda: self._menu(button, app_id))
        button.on_button(2, lambda: self.new_window(app_id))
        self.peek.watch(button, lambda: app_id)
        button.connect("query-tooltip", self._no_tooltip, app_id)
        drag = Gtk.DragSource(actions=Gdk.DragAction.MOVE)
        drag.connect("prepare", lambda *_: Gdk.ContentProvider.new_for_value(app_id))
        drag.connect("drag-begin", lambda d, _drag: (
            self.peek.close(), button.css("dragged", True),
            d.set_icon(Gtk.WidgetPaintable(widget=button.image), self.size // 2, self.size // 2)))
        drag.connect("drag-end", lambda *_: (button.css("dragged", False), self.used()))
        button.add_controller(drag)
        return button

    def _no_tooltip(self, button, *args):
        """The pictures of its windows come instead."""
        if len(self.windows_of(args[-1])) > 1:
            button.stop_emission_by_name("query-tooltip")
        return False

    def spot(self, app_id):
        return app_menu.spot(self.apps.kept[app_id], self)

    # --- what the buttons do ------------------------------------------------------

    def _entry(self, app_id):
        return next((e for e in self.entries if e[0] == app_id), (app_id, None, []))

    def windows_of(self, app_id):
        return self._entry(app_id)[2]

    def activate_app(self, app_id):
        windows = self.windows_of(app_id)
        if not windows:
            self.new_window(app_id)
            return
        focused = next((i for i, w in enumerate(windows) if w["id"] == self.last_focus
                        and not w.get("minimized")), None)
        window = (max(windows, key=lambda w: w.get("focused_at", 0)) if focused is None
                  else windows[(focused + 1) % len(windows)])
        self.send(f"focus {window['id']}")

    def show_app(self, app_id):
        """Brings an app's window, or starts it (a notification was pressed)."""
        windows = self.windows_of(app_id)
        if windows:
            self.send(f"focus {max(windows, key=lambda w: w.get('focused_at', 0))['id']}")
        else:
            app_menu.launch(apps.info(app_id))

    def new_window(self, app_id):
        _id, info, windows = self._entry(app_id)
        if info:
            app_menu.new_window(info, bool(windows))

    def number(self, n, new=False):
        """Super+1..9: the nth button (the ones past the bar's end work too)."""
        self.show_numbers()
        if 0 < n <= len(self.entries):
            app_id = self.entries[n - 1][0]
            (self.new_window if new else self.activate_app)(app_id)

    def show_numbers(self):
        """The icons' numbers, for as long as Ubuntu's dock shows them."""
        settings = drives.SETTINGS
        if settings and not settings.get_boolean("hotkeys-overlay"):
            return
        for i, (app_id, _info, _windows) in enumerate(self.entries[:10]):
            if app_id in self.apps.kept:
                self.apps.kept[app_id].numbered(str((i + 1) % 10))
        if self.numbers_go:
            GLib.source_remove(self.numbers_go)
        seconds = settings.get_double("shortcut-timeout") if settings else 2
        self.numbers_go = GLib.timeout_add(int(seconds * 1000), self._hide_numbers)

    def _hide_numbers(self):
        self.numbers_go = 0
        for button in self.apps.kept.values():
            button.numbered(None)
        return False

    def menu(self):
        self.peek.close()
        return self.clear_view(app_menu.AppMenu())

    def _menu(self, button, app_id):
        _id, info, windows = self._entry(app_id)
        menu = self.menu()
        for window in windows:
            menu.item(window.get("title") or "Window",
                      lambda i=window["id"]: self.send(f"focus {i}"))
        if windows:
            menu.line()
        if info:
            menu.app(info, bool(windows))
            menu.line()
        if info and app_menu.PINS:
            pinned = app_menu.pinned()
            at = pinned.index(app_id) if app_id in pinned else None
            if at:
                menu.item("Move left", lambda: app_menu.pin(app_id, at - 1))
            if at is not None and at < len(pinned) - 1:
                menu.item("Move right", lambda: app_menu.pin(app_id, at + 1))
            menu.item(*(("Pin to the bar", lambda: app_menu.pin(app_id)) if at is None else
                        ("Unpin", lambda: app_menu.unpin(app_id))))
        if windows:
            menu.item("Quit" if len(windows) == 1 else f"Close {len(windows)} windows",
                      lambda: [self.send(f"close {w['id']}") for w in windows], "destructive")
        menu.open_on(button)

    # --- dropped here: an app (from here or the launcher), files --------------------

    def _mark(self, button, how=""):
        if self.marked:
            for css in ("before", "into", "after"):
                self.marked.css(css, False)
        self.marked = button
        if button:
            button.css(how, True)

    def _aim(self, target, x, _y):
        """Shows what a drop would do: open files, or put an app at a place."""
        formats = target.get_current_drop().get_formats()
        self.files = formats.contain_mime_type("text/uri-list") or \
            formats.contain_gtype(Gdk.FileList)
        spot, app_id, button = min(
            ((app_menu.spot(b, self.apps), a, b) for a, b in self.apps.kept.items()),
            key=lambda s: abs(s[0].x + s[0].width / 2 - x))
        if self.files:
            info = self._entry(app_id)[1]
            opens = info and (info.supports_uris() or info.supports_files())
            self._mark(button if opens else None, "into")
            self.at = app_id
            return Gdk.DragAction.COPY if opens else 0
        after = x > spot.x + spot.width / 2
        self._mark(button, "after" if after else "before")
        self.at = app_id, after
        return Gdk.DragAction.MOVE

    def _dropped(self, _target, thing, _x, _y):
        self._mark(None)
        if self.files:
            app_menu.launch(self._entry(self.at)[1], uris=[f.get_uri() for f in thing.get_files()])
            return True
        if not app_menu.PINS or not apps.info(thing):
            return False
        app_id, after = self.at
        if app_id != thing:
            others = [a for a in app_menu.pinned() if a != thing]
            app_menu.pin(thing, others.index(app_id) + after if app_id in others else None)
        return True

    # --- what apps say -----------------------------------------------------------

    def _say_ready(self):
        """A window came while you typed in another one: Zen left you there."""
        wanted = {w["id"]: w for w in self.windows if w.get("attention")}
        for i in self.ready.keys() - wanted.keys():
            self.server.dismiss(self.ready.pop(i))
        for i in wanted.keys() - self.ready.keys():
            info = apps.of_window(wanted[i].get("app_id") or "")
            self.ready[i] = self.server.tell(
                f"{wanted[i].get('title') or 'A window'} is ready", "Press here to go there.", "",
                app=info.get_id().removesuffix(".desktop") if info else "",
                press=lambda i=i: self.send(f"focus {i}"))

    def _badge(self, bus, sender, _path, _iface, _signal, params):
        uri, said = params.unpack()
        app_id = uri.removeprefix("application://")
        badge = self.badges.get(app_id)
        if badge is None or badge["sender"] != sender:
            badge = self.badges[app_id] = {"sender": sender}
        badge.update((k, v) for k, v in said.items() if k in (
            "count", "count-visible", "progress", "progress-visible", "urgent"))
        if sender not in self.watched:
            self.watched[sender] = Gio.bus_watch_name_on_connection(
                bus, sender, Gio.BusNameWatcherFlags.NONE, None, self._gone)
        self.fill()

    def _gone(self, _bus, sender):
        """The app has ended: what it said no longer counts."""
        Gio.bus_unwatch_name(self.watched.pop(sender))
        self.badges = {a: b for a, b in self.badges.items() if b["sender"] != sender}
        self.fill()
