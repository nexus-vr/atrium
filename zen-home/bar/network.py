"""Wi-Fi, cable, mobile broadband and VPN, through NetworkManager's own
library, so nothing waits for a command."""
import gi
from gi.repository import GLib, Gtk

import apps
import rows

gi.require_version("NM", "1.0")
from gi.repository import NM  # noqa: E402

SCAN_SECONDS = 15
ON, COMING = NM.ActiveConnectionState.ACTIVATED, NM.ActiveConnectionState.ACTIVATING


def strength_icon(percent):
    level = ("none" if percent < 20 else "weak" if percent < 40 else "ok" if percent < 50
             else "good" if percent < 80 else "excellent")
    return f"network-wireless-signal-{level}-symbolic"


def ssid_of(access_point):
    """Its name; a hidden network has none."""
    ssid = access_point.get_ssid()
    return NM.utils_ssid_to_utf8(ssid.get_data()) if ssid and ssid.get_size() else ""


class Network(rows.Watched):
    def __init__(self):
        super().__init__()
        self.client = None

        def ready(_source, result):
            try:
                self.client = client = NM.Client.new_finish(result)
            except GLib.Error as error:
                print(f"zen-bar: no NetworkManager: {error.message}", flush=True)
                return
            for signal in ("notify", "device-removed", "connection-added", "connection-removed",
                           "active-connection-removed"):
                client.connect(signal, self.touch)
            for signal in ("device-added", "active-connection-added"):
                client.connect(signal, lambda _c, thing: self._watch(thing))
            for thing in client.get_devices() + client.get_active_connections():
                self._watch(thing)
        NM.Client.new_async(None, ready)

    def _watch(self, thing):
        """A device, a connection in use or an access point: its changes count."""
        thing.connect("notify", self.touch)
        if isinstance(thing, NM.DeviceWifi):
            thing.connect("access-point-added", lambda _d, point: self._watch(point))
            thing.connect("access-point-removed", self.touch)
            for point in thing.get_access_points():
                self._watch(point)
        self.touch()

    # --- what there is --------------------------------------------------------

    def _saved(self, device):
        """The connections for this device. (Its filter_connections() ends the
        program: PyGObject lets go of the list's items twice.)"""
        return [c for c in self.client.get_connections() if device.connection_valid(c)]

    def devices(self, kind):
        """The ones NetworkManager looks after (not those of containers)."""
        return [d for d in (self.client.get_devices() if self.client else [])
                if d.get_device_type() == kind and d.get_state() > NM.DeviceState.UNMANAGED]

    def radio(self, kind="wireless"):
        return bool(self.client) and getattr(self.client, f"{kind}_get_enabled")()

    def set_radio(self, on, kind="Wireless"):
        if self.client:
            self.client.dbus_set_property(NM.DBUS_PATH, NM.DBUS_INTERFACE, f"{kind}Enabled",
                                          GLib.Variant("b", on), -1, None, None)

    def joined(self):
        """(the Wi-Fi in use or being joined, its strength), or None."""
        for device in self.devices(NM.DeviceType.WIFI):
            active = device.get_active_connection()
            if active and active.get_state() in (ON, COMING):
                point = device.get_active_access_point()
                return active, point.get_strength() if point else None
        return None

    def says(self):
        """(icon, words) for the bar."""
        wifi = self.joined()
        if wifi:
            active, strength = wifi
            if active.get_state() == COMING:
                return "network-wireless-acquiring-symbolic", f"Joining {active.get_id()}…"
            if self.client.get_connectivity() in (NM.ConnectivityState.PORTAL,
                                                  NM.ConnectivityState.LIMITED):
                return "network-wireless-no-route-symbolic", f"{active.get_id()} · no internet"
            if strength is None:
                return "network-wireless-connected-symbolic", active.get_id()
            return strength_icon(strength), f"{active.get_id()} · {strength}%"
        first = self.client and self.client.get_primary_connection()
        if first:
            mobile = first.get_connection_type() == "gsm"
            return ("network-cellular-connected-symbolic", "Mobile broadband") if mobile else (
                "network-wired-symbolic", "Wired network")
        return "network-offline-symbolic", "Offline"

    def networks(self):
        """For rows.Rows: every Wi-Fi in reach, the one in use first, then the
        known ones, then the strong ones."""
        found = {}
        for device in self.devices(NM.DeviceType.WIFI):
            saved = self._saved(device)
            active, used = device.get_active_connection(), None
            if active and active.get_state() in (ON, COMING):
                used = active.get_specific_object_path()
            for point in device.get_access_points():
                name = ssid_of(point)
                if not name:
                    continue
                known = found.setdefault(name, {"strength": 0, "use": None, "saved": False,
                                                "point": point, "device": device})
                if point.get_path() == used:
                    known["use"] = active.get_state()
                if point.get_strength() >= known["strength"]:
                    known.update(strength=point.get_strength(), point=point, device=device)
                known["saved"] = known["saved"] or any(point.connection_valid(c) for c in saved)
                known["locked"] = bool(point.get_wpa_flags() or point.get_rsn_flags()
                                       or int(point.get_flags()) & 1)
        self.found = found

        def order(entry):  # (strength in steps, so that the list doesn't jump)
            name, n = entry
            return not n["use"], not n["saved"], -(n["strength"] // 20), name.casefold()
        return [(name, {
            "name": name, "icon": strength_icon(n["strength"]), "on": n["use"] == ON,
            "detail": "Connecting…" if n["use"] == COMING else "",
            "mark": "network-wireless-encrypted-symbolic"
                    if n["locked"] and not n["saved"] and not n["use"] else "",
        }) for name, n in sorted(found.items(), key=order)]

    def cables(self):
        """For rows.Rows: network cards with a cable in, and modems."""
        out = []
        for device in self.devices(NM.DeviceType.ETHERNET) + self.devices(NM.DeviceType.MODEM):
            mobile = device.get_device_type() == NM.DeviceType.MODEM
            if not mobile and device.get_state() == NM.DeviceState.UNAVAILABLE:
                continue
            active = device.get_active_connection()
            state = active.get_state() if active else None
            out.append((NM.Object.get_path(device), {  # (a device's own get_path is udev's)
                "name": "Mobile broadband" if mobile else "Wired",
                "icon": "network-cellular-signal-good-symbolic" if mobile
                        else "network-wired-symbolic",
                "detail": "Connecting…" if state == COMING else active.get_id() if active else "",
                "on": state in (ON, COMING)}))
        return out

    def vpns(self):
        """For rows.Rows: every VPN, by name."""
        out = []
        active = {a.get_uuid(): a for a in self.client.get_active_connections()} \
            if self.client else {}
        for connection in self.client.get_connections() if self.client else ():
            if connection.get_connection_type() not in ("vpn", "wireguard"):
                continue
            state = active[connection.get_uuid()].get_state() \
                if connection.get_uuid() in active else None
            out.append((connection.get_uuid(), {
                "name": connection.get_id(), "icon": "network-vpn-symbolic",
                "detail": "Connecting…" if state == COMING else "", "on": state in (ON, COMING)}))
        return sorted(out, key=lambda v: v[1]["name"].casefold())

    def vpn(self):
        """(uuid, row) of the one the tile is about: in use, else used last."""
        def order(entry):
            uuid, row = entry
            setting = self.client.get_connection_by_uuid(uuid).get_setting_connection()
            return not row["on"], -setting.get_timestamp()
        return min(self.vpns(), key=order, default=(None, None))

    # --- what to do -----------------------------------------------------------

    def _start(self, connection, device=None, point=None):
        def done(client, result):
            try:
                client.activate_connection_finish(result)
            except GLib.Error as error:
                print(f"zen-bar: {error.message}", flush=True)
        self.client.activate_connection_async(connection, device, point, None, done)

    def _stop(self, active):
        self.client.deactivate_connection_async(active, None, None)

    @staticmethod
    def _last_used(connections):
        return max(connections, key=lambda c: c.get_setting_connection().get_timestamp(),
                   default=None)

    def join(self, name):
        """A known network comes up; for a new one NetworkManager asks the
        desktop service for the password."""
        n = self.found.get(name)
        if not n or n["use"]:
            return
        point, device = n["point"], n["device"]
        saved = [c for c in self._saved(device) if point.connection_valid(c)]
        if saved:
            self._start(self._last_used(saved), device, point.get_path())
        elif int(point.get_rsn_flags() | point.get_wpa_flags()) & 0x200:
            apps.settings("wifi")  # a company's, with user names and certificates
        else:
            def done(client, result):
                try:
                    client.add_and_activate_connection_finish(result)
                except GLib.Error as error:
                    print(f"zen-bar: {error.message}", flush=True)
            self.client.add_and_activate_connection_async(None, device, point.get_path(), None,
                                                          done)

    def set_cable(self, path, on):
        device = self.client.get_device_by_path(path)
        if not device:
            return
        active = device.get_active_connection()
        if not on:
            if active:
                self._stop(active)
            return
        if device.get_device_type() == NM.DeviceType.MODEM and not self.radio("wwan"):
            self.set_radio(True, "Wwan")
        self._start(self._last_used(self._saved(device)), device)

    def set_vpn(self, uuid, on):
        if on:
            self._start(self.client.get_connection_by_uuid(uuid))
            return
        for active in self.client.get_active_connections():
            if active.get_uuid() == uuid:
                self._stop(active)

    def scan(self):
        for device in self.devices(NM.DeviceType.WIFI):
            device.request_scan_async(None, None)


def page(bar, network):
    """The Control Center's Network tab."""
    popover = bar._page("wifi", "Network")
    switch = Gtk.Switch(valign=Gtk.Align.CENTER)
    moved = switch.connect("notify::active", lambda s, _p: network.set_radio(s.get_active()))
    box = bar._menu_box(popover, "Wi-Fi", switch)
    near = rows.Rows(lambda name: rows.Row(lambda: network.join(name)))
    scroller = Gtk.ScrolledWindow(propagate_natural_height=True, max_content_height=300)
    scroller.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
    scroller.set_child(near)
    box.append(scroller)
    cables = rows.Rows(lambda path: rows.SwitchRow(lambda on: network.set_cable(path, on)))
    box.append(cables)
    title = Gtk.Label(label="VPN", xalign=0)
    title.add_css_class("qs-subtitle")
    box.append(title)
    vpns = rows.Rows(lambda uuid: rows.SwitchRow(lambda on: network.set_vpn(uuid, on)))
    box.append(vpns)
    for widget in bar._settings_row(popover, "Network settings…", "network"):
        box.append(widget)

    def fill(*_):
        on, there = network.radio(), bool(network.devices(NM.DeviceType.WIFI))
        rows.set_switch(switch, moved, on)
        switch.set_sensitive(there)
        near.fill(network.networks() if on else [],
                  "No Wi-Fi adapter" if not there else "Searching…" if on else "Wi-Fi is off")
        cables.fill(network.cables())
        found = network.vpns()
        vpns.fill(found)
        title.set_visible(bool(found))
    network.connect("changed", lambda *_: box.get_mapped() and fill())
    timer = 0

    def look():  # for new networks, as long as somebody is looking
        nonlocal timer
        if timer and not box.get_mapped():
            timer = 0
            return False
        network.scan()
        timer = timer or GLib.timeout_add_seconds(SCAN_SECONDS, look)
        return True
    popover.connect("show", lambda *_: (fill(), timer or look()))
