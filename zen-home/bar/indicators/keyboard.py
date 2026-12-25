"""The on-screen keyboard's button, and the one that shows what the controllers
do. With two or more keyboard layouts the one in use stands beside them ("en"):
press it for the others. When holding the pointer still clicks (Settings >
Accessibility), another button says that the next time is a right click, ..."""
import json
import os

from gi.repository import Gio, GLib, Gtk

HOME = os.path.dirname(os.path.dirname(os.path.dirname(os.path.realpath(__file__))))
RUNTIME = os.environ.get("XDG_RUNTIME_DIR", f"/run/user/{os.getuid()}")
LAYOUTS = os.path.join(RUNTIME, "zen-layouts.json")  # shell/parts/input.py writes it
CLICKS = (("Double click", "double"), ("Right click", "right"), ("Drag, then drop", "drag"))


def create(bar):
    return Sign(bar)


class Sign(Gtk.Box):
    def __init__(self, bar):
        super().__init__(spacing=2)
        self.menu = bar._clear_view(Gtk.Popover())
        self.button = Gtk.MenuButton(popover=self.menu, tooltip_text="Keyboard layout")
        self.button.add_css_class("bar-button")
        self.button.add_css_class("bar-tool")
        self.append(self.button)
        keyboard = bar._button("input-keyboard-symbolic", "On-screen keyboard", self.toggle)
        controls = bar._button("input-gaming-symbolic", "Controls", self.guide)
        clicks = Gtk.MenuButton(icon_name="input-mouse-symbolic", tooltip_text="Next click",
                                popover=self.next_click(bar))
        clicks.add_css_class("bar-button")
        for button in (keyboard, clicks, controls):
            button.add_css_class("bar-tool")
            self.append(button)
        self.mouse = Gio.Settings.new("org.gnome.desktop.a11y.mouse")
        self.mouse.bind("dwell-click-enabled", clicks, "visible", Gio.SettingsBindFlags.GET)
        self.monitor = Gio.File.new_for_path(LAYOUTS).monitor_file(Gio.FileMonitorFlags.WATCH_MOVES, None)
        self.monitor.connect("changed", lambda *_: self.fill())
        self.fill()

    @staticmethod
    def next_click(bar):
        def pick(_button, click):
            menu.popdown()
            with open(os.path.join(RUNTIME, "zen-control"), "w") as zen:
                zen.write(f"dwell next {click}\n")
        menu = bar._clear_view(Gtk.Popover())
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        for text, click in CLICKS:
            row = Gtk.Button(label=text)
            row.get_child().set_xalign(0)
            row.add_css_class("menu-item")
            row.connect("clicked", pick, click)
            box.append(row)
        menu.set_child(box)
        return menu

    def toggle(self, _button):
        """It runs already (hooks/session.d/30-keyboard); if not, it starts."""
        def done(bus, result):
            try:
                bus.call_finish(result)
            except GLib.Error:
                Gio.Subprocess.new([os.path.join(HOME, "hooks", "session.d", "30-keyboard")],
                                   Gio.SubprocessFlags.NONE)
        Gio.bus_get_sync(Gio.BusType.SESSION, None).call(
            "dev.atrium.Keyboard", "/dev/atrium/Keyboard", "org.gtk.Actions", "Activate",
            GLib.Variant("(sava{sv})", ("toggle", [], {})), None,
            Gio.DBusCallFlags.NO_AUTO_START, 2000, None, done)

    def guide(self, _button):
        Gio.Subprocess.new([os.path.join(HOME, "guide", "zen-guide")], Gio.SubprocessFlags.NONE)

    def fill(self):
        try:
            with open(LAYOUTS) as file:
                found = json.load(file)
        except (OSError, ValueError):
            found = {}
        layouts, current = found.get("layouts", []), found.get("current", 0)
        self.button.set_visible(len(layouts) > 1)
        if len(layouts) < 2:
            return
        self.button.set_label(layouts[current]["short"])
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        for i, layout in enumerate(layouts):
            row = Gtk.Button(label=layout["name"])
            row.get_child().set_xalign(0)
            row.add_css_class("menu-item")
            if i == current:
                row.add_css_class("current")
            row.connect("clicked", self.pick, i)
            box.append(row)
        self.menu.set_child(box)

    def pick(self, _button, i):
        self.menu.popdown()
        Gio.Subprocess.new([os.path.join(HOME, "shell", "zen-shell"), f"input-layout:{i}"],
                           Gio.SubprocessFlags.NONE)
