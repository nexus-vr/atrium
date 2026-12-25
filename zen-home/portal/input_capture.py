"""One pointer and keyboard for two computers, as programs like Deskflow want it
(org.freedesktop.impl.portal.InputCapture). On a desk the pointer leaves over the edge of the screen;
in the room there is no edge. The other computer gets a window instead: press on it, and your
pointer, clicks and keys go there until you press on something else, such as the sign on the bar, or
something else gets the keyboard, such as a box that asks for a password, or the lock. Closing the
window ends it for good. You are asked each time a program wants this. It is one way: nobody over
there can do anything here."""
import itertools
import signal

import gi

import sharing
import who
from common import Gdk, Gio, GLib, Gtk, Panel
from eis import ToThem
from keyboard import Keyboard
from service import Interface, Request, Session

gi.require_version("GdkWayland", "4.0")
gi.require_version("GLibUnix", "2.0")
from gi.repository import GdkWayland, GLibUnix  # noqa: E402

KEYS, POINTER = 1, 2
SCREEN = 1920, 1080  # what the app thinks our screen is
SPEED = 2  # of their pointer, in pixels for one of the window's
BUTTONS = {1: 0x110, 2: 0x112, 3: 0x111, 8: 0x113, 9: 0x114}  # GTK's number: Linux's
CSS = """
window.other-computer { background-color: #171717; color: #fafafa; }
.other-computer label { font-size: 15px; color: #a3a3a3; }
.other-computer .side { border: 1.5px dotted #737373; border-radius: 16px; margin: 14px; }
.other-computer .side:hover { background-color: #262626; }
.other-computer.on .side { border-style: solid; border-color: #fafafa; }
.other-computer.on label { color: #fafafa; }
"""


class Allow(Panel):
    def __init__(self, app, name, answer):
        super().__init__(app, "Another computer", cancel=lambda: answer(False))
        self.label("Use another computer from here?", "panel-title")
        self.label(f"{name} wants to pass on what you point at, press and type. It gets a window: "
                   "only what you do on it goes to the other computer.")

        def yes():
            self.on_cancel = None
            self.close()
            answer(True)
        self.buttons(("Cancel", "", self.close), ("Allow", "panel-primary", yes))


class Pad(Gtk.Window):
    """The other computer's window; with one on each side of yours, a part for each."""

    def __init__(self, session, sides):
        super().__init__(title=f"Other computer ({session.name})", default_width=640,
                         default_height=400)
        self.add_css_class("other-computer")
        self.session, self.sides, self.last, self.held = session, sides, None, set()
        self.row = Gtk.Box(homogeneous=True)
        self.set_child(self.row)
        self.texts = []
        for _barrier, side in sides:
            label = Gtk.Label(wrap=True, justify=Gtk.Justification.CENTER, hexpand=True,
                              vexpand=True)
            label.add_css_class("side")
            self.row.append(label)
            self.texts.append((label, f"The computer {side}\n\nPress here to use it"))
        moves, press, wheel, keys = (
            Gtk.EventControllerMotion(), Gtk.GestureClick(button=0),
            Gtk.EventControllerScroll(flags=Gtk.EventControllerScrollFlags.BOTH_AXES),
            Gtk.EventControllerKey(propagation_phase=Gtk.PropagationPhase.CAPTURE))
        moves.connect("motion", self._moved)
        moves.connect("leave", lambda *_: setattr(self, "last", None))
        press.connect("pressed", self._pressed)
        press.connect("released", self._released)
        wheel.connect("scroll", self._scrolled)
        keys.connect("key-pressed", lambda _k, _v, code, _s: self._key(code - 8, True))
        keys.connect("key-released", lambda _k, _v, code, _s: self._key(code - 8, False))
        for controller in (moves, press, wheel, keys):
            self.add_controller(controller)
        self.connect("map", lambda _w: GdkWayland.WaylandToplevel.set_application_id(
            self.get_surface(), "dev.atrium.OtherComputer"))
        self.connect("notify::is-active", lambda *_: self.is_active() or self.back())
        self.connect("close-request", lambda _w: GLib.idle_add(session.closed) and False)
        self.back()

    def there(self, x):
        """It begins, on the part that was pressed."""
        which = int(x * len(self.sides) / self.get_width())
        self.add_css_class("on")
        for i, (label, text) in enumerate(self.texts):
            label.set_visible(i == which)
            label.set_text(text.split("\n")[0] + " gets what you do here\n\n"
                           "Press on something else to come back")
        self.get_surface().inhibit_system_shortcuts(None)
        self.session.activate(self.sides[which][0])

    def back(self):
        for down in list(self.held):  # nothing stays pressed
            self._tell(*down, False)
        self.last = None
        if self.session.active:
            if self.get_surface():
                self.get_surface().restore_system_shortcuts()
            self.session.deactivate()
        self.remove_css_class("on")
        for label, text in self.texts:
            label.set_visible(True)
            label.set_text(text)

    def _tell(self, what, code, down):
        (self.held.add if down else self.held.discard)((what, code))
        getattr(self.session.wire, what)(code, down)

    def _moved(self, _controller, x, y):
        if self.session.active and self.last:
            self.session.wire.move((x - self.last[0]) * SPEED, (y - self.last[1]) * SPEED)
        self.last = x, y

    def _pressed(self, gesture, _count, x, _y):
        if self.session.active:
            self._tell("button", BUTTONS.get(gesture.get_current_button(), 0x110), True)
        else:
            self.there(x)

    def _released(self, gesture, *_):
        code = BUTTONS.get(gesture.get_current_button(), 0x110)
        if ("button", code) in self.held:
            self._tell("button", code, False)

    def _scrolled(self, controller, x, y):
        if self.session.active:
            step = 1 if controller.get_unit() == Gdk.ScrollUnit.WHEEL else 15
            self.session.wire.scroll(x / step, y / step)
        return self.session.active

    def _key(self, code, down):
        if self.session.active and down != (("key", code) in self.held):
            self._tell("key", code, down)
        return self.session.active


class Link(Session):
    """What one app has: the window while it is enabled, and its end of the wire."""

    def __init__(self, portal, path):
        super().__init__(portal.bus, path, self._ended)
        self.portal, self.name, self.sides = portal, "", []
        self.wire = self.pad = None
        self.active = 0

    def connect(self):
        keyboard = Keyboard()  # for the layouts
        keyboard.close()
        self.wire = ToThem(keyboard.keymap)
        self.wire.listen()
        return self.wire.other_end

    def show(self, on):
        if self.pad:
            pad, self.pad = self.pad, None
            pad.back()
            pad.destroy()
        if on and self.sides and self.wire:
            self.pad = Pad(self, self.sides)
            self.pad.present()

    def activate(self, barrier):
        self.active = next(self.portal.numbers)
        sharing.add("input", "Your pointer and keys", self.name, ends_on=signal.SIGUSR1)
        self.wire.start(self.active)
        self.portal.emit("Activated", self.path, {
            "activation_id": GLib.Variant("u", self.active),
            "cursor_position": GLib.Variant("(dd)", self.edges[barrier]),
            "barrier_id": GLib.Variant("u", barrier)})

    def deactivate(self):
        number, self.active = self.active, 0
        self.wire.stop()
        sharing.remove()
        self.portal.emit("Deactivated", self.path, {
            "activation_id": GLib.Variant("u", number)})

    def closed(self):
        """You closed the window: that's the end of it."""
        if self.pad:
            self.pad.back()
            self.pad = None
            self.portal.emit("Disabled", self.path, {})
            self.end()

    def _ended(self):
        self.show(False)
        if self.wire:
            self.wire.close()
        self.portal.links.pop(self.path, None)


class InputCapture(Interface):
    NAME = "org.freedesktop.impl.portal.InputCapture"
    METHODS = {"CreateSession2": ("osa{sv}", "a{sv}"), "Start": ("oossa{sv}", "ua{sv}"),
               "GetZones": ("oosa{sv}", "ua{sv}"),
               "SetPointerBarriers": ("oosa{sv}aa{sv}u", "ua{sv}"),
               "Enable": ("osa{sv}", "ua{sv}"), "Disable": ("osa{sv}", "ua{sv}"),
               "Release": ("osa{sv}", "ua{sv}"), "ConnectToEIS": ("osa{sv}", "h")}
    PROPERTIES = {"SupportedCapabilities": ("u", KEYS | POINTER), "version": ("u", 2)}
    SIGNALS = {"Disabled": "oa{sv}", "Activated": "oa{sv}", "Deactivated": "oa{sv}",
               "ZonesChanged": "oa{sv}"}

    def __init__(self, bus, path, app):
        super().__init__(bus, path)
        self.app, self.links, self.numbers = app, {}, itertools.count(1)
        GLibUnix.signal_add(GLib.PRIORITY_DEFAULT, signal.SIGUSR1, self.stop)

    def stop(self):
        """The word of the bar's sign."""
        for link in self.links.values():
            if link.active:
                link.pad.back()
        return True

    def CreateSession2(self, session, _app_id, _options):
        self.links[session] = Link(self, session)
        return ({},)

    def Start(self, handle, session, app_id, _parent, options, call):
        link = self.links[session]
        link.name = who.asks(self.bus, handle, app_id)[1]

        def answer(yes):
            request.remove()
            can = options["capabilities"] & (KEYS | POINTER)
            call.reply(0 if yes else 1, {"capabilities": GLib.Variant("u", can)} if yes else {})
        panel = Allow(self.app, link.name, answer)
        request = Request(self.bus, handle, panel.close)
        panel.present()

    def GetZones(self, *_):
        return 0, {"zones": GLib.Variant("a(uuii)", [(*SCREEN, 0, 0)]),
                   "zone_set": GLib.Variant("u", 1)}

    def SetPointerBarriers(self, _handle, session, _app_id, _options, barriers, _zones):
        """Where the app wants to be told that the pointer leaves: each is a side of ours."""
        link, failed = self.links[session], []
        link.sides, link.edges = [], {}
        for barrier in barriers:
            number, (x, y, x2, y2) = barrier["barrier_id"], barrier["position"]
            side = (x == x2 and {0: "on the left", SCREEN[0]: "on the right"}.get(x)
                    or y == y2 and {0: "above", SCREEN[1]: "below"}.get(y))
            if side:
                link.sides.append((number, side))
                link.edges[number] = (x + x2) / 2, (y + y2) / 2
            else:
                failed.append(number)
        order = ["on the left", "above", "below", "on the right"]
        link.sides.sort(key=lambda one: order.index(one[1]))
        return 0, {"failed_barriers": GLib.Variant("au", failed)}

    def Enable(self, session, _app_id, _options):
        self.links[session].show(True)
        return 0, {}

    def Disable(self, session, _app_id, _options):
        self.links[session].show(False)
        return 0, {}

    def Release(self, session, _app_id, _options):
        """The pointer has come back from over there."""
        if self.links[session].active:
            self.links[session].pad.back()
        return 0, {}

    def ConnectToEIS(self, session, _app_id, _options, call):
        call.reply(0, files=Gio.UnixFDList.new_from_array([self.links[session].connect()]))
