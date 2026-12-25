"""Settings > Displays shows the headset, as one screen that is as it is: there is nothing to
arrange. GNOME asks its window manager (Mutter), which answers here."""
from common import Gio, GLib

NAME, PATH = "org.gnome.Mutter.DisplayConfig", "/org/gnome/Mutter/DisplayConfig"
XML = f"""<node><interface name="{NAME}">
<method name="GetCurrentState">
  <arg type="u" direction="out"/><arg type="a((ssss)a(siiddada{{sv}})a{{sv}})" direction="out"/>
  <arg type="a(iiduba(ssss)a{{sv}})" direction="out"/><arg type="a{{sv}}" direction="out"/></method>
<method name="ApplyMonitorsConfig">
  <arg type="u" direction="in"/><arg type="u" direction="in"/>
  <arg type="a(iiduba(ssa{{sv}}))" direction="in"/><arg type="a{{sv}}" direction="in"/></method>
<signal name="MonitorsChanged"/>
<property name="PowerSaveMode" type="i" access="readwrite"/>
<property name="PanelOrientationManaged" type="b" access="read"/>
<property name="ApplyMonitorsConfigAllowed" type="b" access="read"/>
<property name="NightLightSupported" type="b" access="read"/>
<property name="HasExternalMonitor" type="b" access="read"/>
</interface></node>"""
WORDS = {}
HEADSET = ("HEADSET-1", "ATR", "Quest 2", "1")
PIXELS = 3664, 1920  # both eyes
VALUES = {"PowerSaveMode": ("i", 0), "PanelOrientationManaged": ("b", True),
          "ApplyMonitorsConfigAllowed": ("b", True), "NightLightSupported": ("b", True),
          "HasExternalMonitor": ("b", False)}


def state():
    yes = GLib.Variant("b", True)
    mode = ("%dx%d@72" % PIXELS, *PIXELS, 72.0, 1.0, [1.0], {"is-current": yes, "is-preferred": yes})
    return GLib.Variant("(ua((ssss)a(siiddada{sv})a{sv})a(iiduba(ssss)a{sv})a{sv})", (
        1, [(HEADSET, [mode], {"display-name": GLib.Variant("s", "Atrium headset"),
                               "is-builtin": yes})],
        [(0, 0, 1.0, 0, True, [HEADSET], {})], {}))


def call(_bus, _sender, _path, _interface, method, _arguments, answer):
    if method == "GetCurrentState":
        answer.return_value(state())
    else:
        answer.return_dbus_error("org.freedesktop.DBus.Error.NotSupported",
                                 "The headset's picture can't be changed here.")


def start(shell):
    bus = shell.get_dbus_connection()
    bus.register_object(PATH, Gio.DBusNodeInfo.new_for_xml(XML).interfaces[0], call,
                        lambda *asked: GLib.Variant(*VALUES[asked[4]]), lambda *_: True)
    Gio.bus_own_name_on_connection(bus, NAME, Gio.BusNameOwnerFlags.NONE, None, None)
