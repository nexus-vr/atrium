"""The system tray: apps that keep an icon in the top bar (StatusNotifierItem,
what Ubuntu's AppIndicator extension shows), with their menus (dbusmenu)."""
import os

from gi.repository import Gdk, Gio, GLib, Gtk

import rows

WATCHER = "org.kde.StatusNotifierWatcher"
ITEM = "org.kde.StatusNotifierItem"
MENU = "com.canonical.dbusmenu"
XML = """
<node><interface name="org.kde.StatusNotifierWatcher">
  <method name="RegisterStatusNotifierItem"><arg type="s" direction="in"/></method>
  <method name="RegisterStatusNotifierHost"><arg type="s" direction="in"/></method>
  <property name="RegisteredStatusNotifierItems" type="as" access="read"/>
  <property name="IsStatusNotifierHostRegistered" type="b" access="read"/>
  <property name="ProtocolVersion" type="i" access="read"/>
  <signal name="StatusNotifierItemRegistered"><arg type="s"/></signal>
  <signal name="StatusNotifierItemUnregistered"><arg type="s"/></signal>
  <signal name="StatusNotifierHostRegistered"/>
</interface></node>"""
CSS = """
.tray-item { padding: 0 6px; min-width: 28px; }
.tray-item label { font-size: 14px; }
"""
TALLEST = 460       # pixels; a longer menu scrolls


class Tray(Gtk.Box):
    def __init__(self, bar):
        super().__init__(spacing=2)
        self.bar = bar
        self.items = {}    # "bus name/path" -> Item
        self.bus = None
        self.interface = Gio.DBusNodeInfo.new_for_xml(XML).interfaces[0]
        Gio.bus_own_name(Gio.BusType.SESSION, WATCHER, Gio.BusNameOwnerFlags.NONE,
                         self._on_bus, None, None)

    def _on_bus(self, bus, _name):
        self.bus = bus
        bus.register_object("/StatusNotifierWatcher", self.interface, self._call, self._get, None)
        bus.emit_signal(None, "/StatusNotifierWatcher", WATCHER,
                        "StatusNotifierHostRegistered", None)

    def _get(self, _bus, _sender, _path, _iface, name):
        if name == "RegisteredStatusNotifierItems":
            return GLib.Variant("as", list(self.items))
        if name == "IsStatusNotifierHostRegistered":
            return GLib.Variant("b", True)
        return GLib.Variant("i", 0)

    def _call(self, bus, sender, _path, _iface, method, params, invocation):
        invocation.return_value(None)
        if method != "RegisterStatusNotifierItem":
            return
        service = params.unpack()[0]
        # apps give their bus name, or only the item's path (Ayatana)
        name, path = (sender, service) if service.startswith("/") \
            else (service, "/StatusNotifierItem")
        key = name + path
        if key in self.items:
            return
        item = Item(self.bar, bus, name, path)
        self.items[key] = item
        self.append(item)
        bus.emit_signal(None, "/StatusNotifierWatcher", WATCHER, "StatusNotifierItemRegistered",
                        GLib.Variant("(s)", (key,)))

        def gone(*_):
            old = self.items.pop(key, None)
            if old:
                old.close()
                self.remove(old)
                bus.emit_signal(None, "/StatusNotifierWatcher", WATCHER,
                                "StatusNotifierItemUnregistered", GLib.Variant("(s)", (key,)))
        item.watch = Gio.bus_watch_name_on_connection(
            bus, name, Gio.BusNameWatcherFlags.NONE, None, gone)


class Line(Gtk.Separator):
    def __init__(self):
        super().__init__()
        self.add_css_class("qs-sep")

    def fill(self):
        pass


class Entry(rows.Row):
    """A line of an app's menu."""

    def __init__(self, press):
        super().__init__(press)
        self.name.set_max_width_chars(44)

    def fill(self, name, able=True, draw=None, **more):
        """draw(image): shows the entry's picture; False if there is none."""
        super().fill(name, **more)
        self.set_sensitive(able)
        if draw:
            self.icon.set_visible(draw(self.icon))


class Item(Gtk.Button):
    def __init__(self, bar, bus, name, path):
        super().__init__()
        self.add_css_class("bar-button")
        self.add_css_class("tray-item")
        self.bar, self.bus, self.name, self.path = bar, bus, name, path
        self.properties, self.watch, self.popover, self.reading = {}, 0, None, 0
        self.trail = [0]    # the menu you see: 0, and each submenu you went into
        self.image = Gtk.Image(icon_name="application-x-executable-symbolic", pixel_size=18)
        self.text = Gtk.Label(visible=False)
        box = Gtk.Box(spacing=6)
        box.append(self.image)
        box.append(self.text)
        self.set_child(box)
        self.signals = [
            bus.signal_subscribe(name, ITEM, None, path, None, Gio.DBusSignalFlags.NONE,
                                 lambda *_: self.refresh()),
            bus.signal_subscribe(name, MENU, None, None, None, Gio.DBusSignalFlags.NONE,
                                 lambda *_: self._changed())]
        self.connect("clicked", lambda *_: self.pressed())
        for button, press in ((2, self.middle), (3, self.menu)):
            click = Gtk.GestureClick(button=button)
            click.connect("pressed", lambda *_, p=press: p())
            self.add_controller(click)
        wheel = Gtk.EventControllerScroll.new(Gtk.EventControllerScrollFlags.BOTH_AXES
                                              | Gtk.EventControllerScrollFlags.DISCRETE)
        wheel.connect("scroll", self._on_scroll)
        self.add_controller(wheel)
        self.refresh()

    def close(self):
        self.bar.open_menus.discard(self)
        for signal in self.signals:
            self.bus.signal_unsubscribe(signal)
        if self.watch:
            Gio.bus_unwatch_name(self.watch)
        if self.popover:
            self.popover.popdown()
            self.popover.unparent()
            self.popover = None

    def _call(self, path, interface, method, values, done=None, wait=3000):
        """done(answer), None if it failed."""
        def got(bus, result):
            try:
                done(bus.call_finish(result).unpack())
            except GLib.Error:
                done(None)
        self.bus.call(self.name, path, interface, method, values, None, Gio.DBusCallFlags.NONE,
                      wait, None, got if done else None)

    # --- its icon -------------------------------------------------------------------

    def refresh(self):
        def got(answer):
            if answer:
                self.properties = answer[0]
                self._show()
        self._call(self.path, "org.freedesktop.DBus.Properties", "GetAll",
                   GLib.Variant("(s)", (ITEM,)), got)

    def _show(self):
        p = self.properties
        attention = p.get("Status") == "NeedsAttention"
        self.set_visible(p.get("Status") != "Passive")
        tip = p.get("ToolTip")
        self.set_tooltip_text((tip[2] if tip and len(tip) > 2 and tip[2] else None)
                              or p.get("Title") or p.get("Id") or "")
        self.text.set_label(p.get("XAyatanaLabel") or "")
        self.text.set_visible(bool(p.get("XAyatanaLabel")))
        if self._draw(self.image, (p.get("AttentionIconName") if attention else None)
                      or p.get("IconName")):
            return
        pixmaps = p.get("AttentionIconPixmap" if attention else "IconPixmap") or p.get("IconPixmap")
        if pixmaps:
            width, height, data = max(pixmaps, key=lambda m: m[0] if m[0] <= 64 else -m[0])
            data = bytes(data)
            if width > 0 and height > 0 and len(data) >= width * height * 4:
                self.image.set_from_paintable(Gdk.MemoryTexture.new(
                    width, height, Gdk.MemoryFormat.A8R8G8B8, GLib.Bytes.new(data), width * 4))

    def _draw(self, image, icon):
        """An icon by its file, from the app's own folder or from the theme."""
        folder = self.properties.get("IconThemePath") or ""
        for file in (icon, *(os.path.join(folder, icon + kind) for kind in (".svg", ".png"))) \
                if icon else ():
            if file.startswith("/") and os.path.exists(file):
                image.set_from_file(file)
                return True
        if icon and Gtk.IconTheme.get_for_display(Gdk.Display.get_default()).has_icon(icon):
            image.set_from_icon_name(icon)
            return True
        return False

    # --- buttons --------------------------------------------------------------------

    def _send(self, method, values=None, done=None):
        self._call(self.path, ITEM, method, values or GLib.Variant("(ii)", (0, 0)), done)

    def _may_come(self):
        """Its window may come to the front: it answers to your press."""
        token = Gdk.Display.get_default().get_app_launch_context().get_startup_notify_id(None, [])
        if token:
            self._send("ProvideXdgActivationToken", GLib.Variant("(s)", (token,)))

    def pressed(self):
        if self.properties.get("ItemIsMenu"):
            self.menu()
            return
        self._may_come()
        # (libappindicator's items, Ubuntu's, have a menu and no Activate)
        self._send("Activate", done=lambda answer: answer is None and self.menu())

    def middle(self):
        self._may_come()
        if self.path.startswith("/org/ayatana/"):
            self._send("XAyatanaSecondaryActivate", GLib.Variant("(u)", (0,)))
        else:
            self._send("SecondaryActivate")

    def _on_scroll(self, _wheel, dx, dy):
        for steps, way in ((dx, "horizontal"), (dy, "vertical")):
            if steps:
                self._send("Scroll", GLib.Variant("(is)", (round(steps), way)))
        return True

    # --- its menu -------------------------------------------------------------------

    def menu(self):
        if self.properties.get("Menu", "/NO_DBUSMENU") in ("", "/NO_DBUSMENU"):
            self._send("ContextMenu")
        else:
            self.bar.open_menus.add(self)   # (the keyboard stays here until it comes)
            self._go([0])

    def _ask(self, method, values, done=None, wait=3000):
        self._call(self.properties["Menu"], MENU, method, values, done, wait)

    def _tell(self, cid, what):
        self._ask("Event", GLib.Variant("(isvu)", (cid, what, GLib.Variant("i", 0), 0)))

    def _go(self, trail):
        """To a level of the menu. Apps may fill it only now, so they are told
        first, and it is read when they have answered."""
        self.trail = trail
        self._ask("AboutToShow", GLib.Variant("(i)", (trail[-1],)),
                  lambda _answer: (self._tell(trail[-1], "opened"), self._read()), 1000)

    def _changed(self):
        """While you look at it: soon, once for many changes in a row."""
        if self.popover and self.popover.get_visible() and not self.reading:
            self.reading = GLib.timeout_add(50, self._read)

    def _read(self):
        self.reading = 0

        def got(answer):
            if answer:
                self._pop(answer[1])
            self.bar.open_menus.discard(self)
            self.bar._give_back_keyboard()
        self._ask("GetLayout", GLib.Variant("(iias)", (0, -1, [])), got)
        return GLib.SOURCE_REMOVE

    def _pop(self, level):
        for depth, cid in enumerate(self.trail[1:], 1):
            below = next((child for child in level[2] if child[0] == cid), None)
            if below is None:       # this submenu is gone
                self.trail = self.trail[:depth]
                break
            level = below
        if self.popover is None:
            self.popover = self.bar._clear_view(Gtk.Popover(has_arrow=False))
            self.popover.add_css_class("control-center")
            self.popover.set_parent(self)
            self.popover.connect("closed", lambda *_: self._tell(0, "closed"))
            self.lines = rows.Rows(self._line)
            self.popover.set_child(Gtk.ScrolledWindow(
                child=self.lines, hscrollbar_policy=Gtk.PolicyType.NEVER,
                propagate_natural_width=True, propagate_natural_height=True,
                max_content_height=TALLEST))
        self.lines.fill(self._lines(level))
        self.popover.popup()

    def _lines(self, level):
        """What rows.Rows needs of a level: [(kind, id), what to show]."""
        out = []
        if len(self.trail) > 1:
            out.append((("back", 0), {"name": self._label(level[1]),
                                      "icon": "go-previous-symbolic"}))
        for cid, props, below in level[2]:
            if props.get("visible") is False:
                continue
            if props.get("type") == "separator":
                out.append((("line", cid), {}))
                continue
            deeper = props.get("children-display") == "submenu" or bool(below)
            out.append((("submenu" if deeper else "entry", cid), {
                "name": self._label(props), "able": props.get("enabled", True),
                "mark": "go-next-symbolic" if deeper else "",
                "on": props.get("toggle-type") in ("checkmark", "radio")
                and props.get("toggle-state") == 1,
                "draw": lambda image, p=props: self._draw_entry(image, p)}))
        return out

    @staticmethod
    def _label(props):
        """(a single _ marks a letter for Alt)"""
        return (props.get("label") or "").replace("__", "\0").replace("_", "").replace("\0", "_")

    def _draw_entry(self, image, props):
        data = props.get("icon-data")
        if not data:
            return self._draw(image, props.get("icon-name"))
        try:
            image.set_from_paintable(Gdk.Texture.new_from_bytes(GLib.Bytes.new(bytes(data))))
        except GLib.Error:
            return False
        return True

    def _line(self, key):
        kind, cid = key
        if kind == "line":
            return Line()
        return Entry({"back": lambda: self._go(self.trail[:-1]),
                      "submenu": lambda: self._go(self.trail + [cid]),
                      "entry": lambda: self._picked(cid)}[kind])

    def _picked(self, cid):
        self.popover.popdown()
        self._may_come()
        self._tell(cid, "clicked")
