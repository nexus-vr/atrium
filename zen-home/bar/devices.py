"""Bluetooth (BlueZ, over D-Bus) and printers: the Control Center's Devices tab."""
import subprocess
import threading

from gi.repository import Gio, GLib, Gtk

import rows

BLUEZ = "org.bluez"


class Bluetooth(rows.Watched):
    def __init__(self):
        super().__init__()
        self.manager, self.busy = None, set()   # busy: devices coming or going

        def ready(_source, result):
            try:
                self.manager = Gio.DBusObjectManagerClient.new_for_bus_finish(result)
            except GLib.Error:
                return
            for signal in ("object-added", "object-removed", "interface-added",
                           "interface-removed", "interface-proxy-properties-changed",
                           "notify::name-owner"):
                self.manager.connect(signal, self.touch)
            self.touch()
        Gio.DBusObjectManagerClient.new_for_bus(
            Gio.BusType.SYSTEM, Gio.DBusObjectManagerClientFlags.DO_NOT_AUTO_START, BLUEZ, "/",
            None, None, None, ready)

    def _all(self, interface):
        """{path: the properties} of every object that has this interface."""
        out = {}
        for thing in self.manager.get_objects() if self.manager else ():
            proxy = thing.get_interface(f"{BLUEZ}.{interface}")
            if proxy:
                out[thing.get_object_path()] = {
                    name: proxy.get_cached_property(name).unpack()
                    for name in proxy.get_cached_property_names() or ()}
        return out

    def there(self):
        return bool(self._all("Adapter1"))

    def powered(self):
        return any(a.get("Powered") for a in self._all("Adapter1").values())

    def set_powered(self, on):
        for path in self._all("Adapter1"):
            self.manager.get_connection().call(
                BLUEZ, path, "org.freedesktop.DBus.Properties", "Set",
                GLib.Variant("(ssv)", (f"{BLUEZ}.Adapter1", "Powered", GLib.Variant("b", on))),
                None, Gio.DBusCallFlags.NONE, 10000, None, None)

    def devices(self):
        """The paired ones, connected first: [(path, name, icon, connected,
        battery percent or None)]. One line per device: a keyboard with
        several slots is there once for each."""
        charge, out = self._all("Battery1"), {}
        for path, d in self._all("Device1").items():
            name = d.get("Alias") or d.get("Name") or d.get("Address", "")
            if d.get("Paired") and (name not in out or d.get("Connected")):
                out[name] = (path, name, d.get("Icon") or "bluetooth", d.get("Connected", False),
                             charge.get(path, {}).get("Percentage"))
        return sorted(out.values(), key=lambda d: (not d[3], d[1].casefold()))

    def listed(self):
        """For rows.Rows."""
        return [(path, {
            "name": name, "icon": icon + "-symbolic", "on": connected,
            "detail": "…" if path in self.busy else
                      f"{charge}%" if connected and charge is not None else "",
            "tip": "Disconnect" if connected else "Connect",
        }) for path, name, icon, connected, charge in self.devices()]

    def switch(self, path):
        """Connects or disconnects a device."""
        connected = self._all("Device1").get(path, {}).get("Connected")
        self.busy.add(path)
        self.touch()

        def done(bus, result):
            self.busy.discard(path)
            self.touch()
            try:
                bus.call_finish(result)
            except GLib.Error as error:
                print(f"zen-bar: Bluetooth: {error.message}", flush=True)
        self.manager.get_connection().call(
            BLUEZ, path, f"{BLUEZ}.Device1", "Disconnect" if connected else "Connect", None, None,
            Gio.DBusCallFlags.NONE, 30000, None, done)


def _printers():
    """For rows.Rows. (CUPS has no signals: asked when the tab opens.)"""
    def ask(*command):
        try:
            return subprocess.run(command, capture_output=True, text=True, timeout=5).stdout
        except (OSError, subprocess.SubprocessError):
            return ""
    default = ask("lpstat", "-d").strip().rpartition(": ")[2]
    out = []
    for line in ask("lpstat", "-p").splitlines():
        if line.startswith("printer "):
            name = line.split()[1]
            state = "printing" if "printing" in line else "off" if "disabled" in line else "ready"
            out.append((name, {"name": name.replace("_", " "), "icon": "printer-symbolic",
                               "detail": ("default · " if name == default else "") + state}))
    return out


def page(bar, bluetooth):
    popover = bar._page("devices", "Devices")
    switch = Gtk.Switch(valign=Gtk.Align.CENTER)
    moved = switch.connect("notify::active",
                           lambda s, _p: bluetooth.set_powered(s.get_active()))
    box = bar._menu_box(popover, "Bluetooth", switch)
    paired = rows.Rows(lambda path: rows.Row(lambda: bluetooth.switch(path)))
    box.append(paired)
    for widget in bar._settings_row(popover, "Bluetooth settings…", "bluetooth"):
        box.append(widget)
    line = Gtk.Separator()
    line.add_css_class("qs-sep")
    box.append(line)
    title = Gtk.Label(label="Printers", xalign=0)
    title.add_css_class("qs-title")
    box.append(title)
    printers = rows.Rows(lambda _name: rows.Row(lambda: bar.settings("printers")))
    box.append(printers)
    for widget in bar._settings_row(popover, "Printer settings…", "printers"):
        box.append(widget)

    def fill(*_):
        there, on = bluetooth.there(), bluetooth.powered()
        rows.set_switch(switch, moved, on)
        switch.set_sensitive(there)
        paired.fill(bluetooth.listed() if on else [],
                    "No Bluetooth adapter" if not there else
                    "No paired devices" if on else "Bluetooth is off")
    bluetooth.connect("changed", fill)
    fill()

    def ask_printers(*_):
        def work():
            found = _printers()
            GLib.idle_add(lambda: printers.fill(found, "No printers added") and False)
        threading.Thread(target=work, daemon=True).start()
    ask_printers()  # now, too: rows that come later move the others under your ray
    popover.connect("show", ask_printers)
