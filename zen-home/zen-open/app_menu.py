"""The menu of an app's icon, the same in the launcher and on the bar; the
pinned apps (GNOME's list); and starting an app because of a click."""
from gi.repository import Gdk, Gio, GLib, Gtk

import apps



def settings(schema):
    """Settings of GNOME's, None if this PC doesn't have them."""
    there = Gio.SettingsSchemaSource.get_default().lookup(schema, True)
    return Gio.Settings.new(schema) if there else None


PINS = settings("org.gnome.shell")


def pinned():
    return PINS.get_strv("favorite-apps") if PINS else []


def pin(app_id, place=None):
    """Pins an app, or moves it to another place (0 is the first)."""
    others = [a for a in pinned() if a != app_id]
    others.insert(len(others) if place is None else place, app_id)
    PINS.set_strv("favorite-apps", others)


def unpin(app_id):
    PINS.set_strv("favorite-apps", [a for a in pinned() if a != app_id])


def launch(info, action=None, fast=None, uris=(), options=()):
    """Starts an app. The token tells its first window that a click asked for it."""
    if info:
        context = Gdk.Display.get_default().get_app_launch_context()
        apps.start(info, uris, action, fast, context.get_startup_notify_id(info, []), options)
        if not uris and not options:
            apps.record(info.get_id())


def show_folder(uri):
    """In Files, or what you have in its place."""
    files = Gio.AppInfo.get_default_for_type("inode/directory", True)
    launch(apps.info(files.get_id()) if files else None, uris=[uri])


def new_window(info, running):
    """An app already running may only come to the front when started again;
    its own "new window" action always makes one."""
    launch(info, next((a for a in info.list_actions() if a.lower().replace("_", "-")
                       in ("new-window", "newwindow", "new-empty-window")), None)
           if running else None)


def area(x, y, width=1, height=1):
    rect = Gdk.Rectangle()
    rect.x, rect.y, rect.width, rect.height = map(int, (x, y, width, height))
    return rect


def spot(widget, parent):
    """Where a widget is on another, to point a menu at it."""
    _ok, box = widget.compute_bounds(parent)
    return area(box.get_x(), box.get_y(), box.get_width(), box.get_height())


class AppMenu(Gtk.Popover):
    def __init__(self):
        super().__init__(has_arrow=False)
        self.box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        self.set_child(self.box)
        self.connect("closed", lambda p: GLib.idle_add(lambda: p.unparent() and False))

    def item(self, text, run, css=None):
        row = Gtk.Button(label=text)
        row.get_child().set_xalign(0)
        row.get_child().set_ellipsize(3)
        row.get_child().set_max_width_chars(32)
        row.add_css_class("menu-item")
        if css:
            row.add_css_class(css)
        row.connect("clicked", lambda *_: (self.popdown(), run()))
        self.box.append(row)

    def say(self, text):
        label = Gtk.Label(label=text, xalign=0)
        label.add_css_class("menu-text")
        self.box.append(label)

    def line(self):
        separator = Gtk.Separator()
        separator.add_css_class("qs-sep")
        self.box.append(separator)

    def app(self, info, running, done=lambda: None):
        """What every app has. done(): something was started."""
        actions = info.list_actions()
        if not running or not any("window" in a.lower() for a in actions):
            self.item("New Window" if running else "Open",
                      lambda: (new_window(info, running), done()))
        for action in actions:
            self.item(info.get_action_name(action), lambda a=action: (launch(info, a), done()))
        if not running and apps.two_cards():
            fast = not info.get_boolean("PrefersNonDefaultGPU")
            self.item(f"Open on the {'fast' if fast else 'built-in'} graphics card",
                      lambda: (launch(info, fast=fast), done()))
        # as on Ubuntu: App Center for snaps, GNOME Software for the rest
        snap = info.get_string("X-SnapInstanceName")
        store = apps.info("snap-store_snap-store.desktop" if snap else "org.gnome.Software.desktop")
        if store:
            self.item("App details", lambda: (launch(store, options=[
                snap or f"--details={info.get_id()}"]), done()))

    def open_at(self, parent, x, y):
        self.set_parent(parent)
        self.set_pointing_to(area(x, y))
        self.popup()

    def open_on(self, button):
        """Beside a button that may go away meanwhile."""
        self.set_parent(button.get_parent())
        self.set_pointing_to(spot(button, button.get_parent()))
        self.popup()
