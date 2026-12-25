"""Batteries (headset, controllers, the PC and what is connected to it), the
power mode, and two lights: the headset's screens and the keyboard's."""
import json
import os
import subprocess
import threading

from gi.repository import Gio, GLib

import rows

HEADSET_FILE = os.path.join(os.environ.get("XDG_RUNTIME_DIR", f"/run/user/{os.getuid()}"),
                            "zen-battery.json")   # from headset/zen-headset-link
MODES = {"performance": "Performance", "balanced": "Balanced", "power-saver": "Power saver"}
LOW, VERY_LOW = 20, 5
# UPower's numbers (its library frees its devices twice when Python asks for
# them, and waits for the service)
LINE_POWER = 1
CHARGING = (1, 4, 5)        # charging, full, waiting to be charged
WARNS = {3: 1, 4: 2, 5: 2}  # low, critical, it acts now


class Battery:
    """own: the PC's. step: 0 fine, 1 low, 2 nearly empty."""

    def __init__(self, key, name, percent, charging, own=False, step=None):
        self.key, self.name, self.own = key, name, own
        self.percent, self.charging = round(percent), charging
        self.step = 0 if charging else step if step is not None else \
            2 if percent <= VERY_LOW else 1 if percent <= LOW else 0
        self.low = self.step > 0
        self.icon = "battery-level-%d%s-symbolic" % (
            self.percent // 10 * 10, "-charging" if charging and percent < 100 else "")


class Power(rows.Watched):
    def __init__(self):
        super().__init__()
        self.upower = self.profiles = self.cookie = None
        self.devices, self.critical = {}, ""    # UPower's devices by their path; see at_the_end()
        self.saving = False
        self.settings = Gio.Settings.new("org.gnome.settings-daemon.plugins.power")
        self.headset = {}
        self.file = Gio.File.new_for_path(HEADSET_FILE).monitor_file(
            Gio.FileMonitorFlags.WATCH_MOVES, None)
        self.file.connect("changed", lambda *_: self._read())
        self._read()

        def ready(_source, result):
            try:
                self.upower = Gio.DBusProxy.new_for_bus_finish(result)
            except GLib.Error:
                return
            self.upower.connect("g-signal", self._upower_signal)
            self.upower.connect("notify::g-name-owner", self._enumerate)
            self._enumerate()
        self._proxy("org.freedesktop.UPower", "/org/freedesktop/UPower",
                    "org.freedesktop.UPower", ready)

        def modes(_source, result):
            try:
                self.profiles = Gio.DBusProxy.new_for_bus_finish(result)
            except GLib.Error:
                return
            self.profiles.connect("g-properties-changed", self.touch)
            self.touch()
        self._proxy("org.freedesktop.UPower.PowerProfiles", "/org/freedesktop/UPower/PowerProfiles",
                    "org.freedesktop.UPower.PowerProfiles", modes)

    @staticmethod
    def _proxy(name, path, interface, ready):
        Gio.DBusProxy.new_for_bus(Gio.BusType.SYSTEM, Gio.DBusProxyFlags.NONE, None, name, path,
                                  interface, None, ready)

    # --- batteries --------------------------------------------------------------

    def _enumerate(self, *_):
        self.devices = {}
        self.touch()

        def paths(proxy, result):
            try:
                for path in proxy.call_finish(result).unpack()[0]:
                    self._add_device(path)
            except GLib.Error:
                pass

        def action(proxy, result):
            try:
                self.critical = proxy.call_finish(result).unpack()[0]
            except GLib.Error:
                pass
        for method, got in (("EnumerateDevices", paths), ("GetCriticalAction", action)):
            self.upower.call(method, None, Gio.DBusCallFlags.NONE, 5000, None, got)

    def _upower_signal(self, _proxy, _sender, signal, params):
        if signal == "DeviceAdded":
            self._add_device(params.unpack()[0])
        elif signal == "DeviceRemoved":
            self.devices.pop(params.unpack()[0], None)
            self.touch()

    def _add_device(self, path):
        def ready(_source, result):
            try:
                self.devices[path] = device = Gio.DBusProxy.new_for_bus_finish(result)
            except GLib.Error:
                return
            device.connect("g-properties-changed", self.touch)
            self.touch()
        self._proxy("org.freedesktop.UPower", path, "org.freedesktop.UPower.Device", ready)

    def _read(self):
        try:
            with open(HEADSET_FILE) as file:
                self.headset = json.load(file)
        except (OSError, ValueError):
            self.headset = {}
        self.touch()

    def batteries(self):
        out = []
        for key, name in (("headset", "Headset"), ("left", "Left controller"),
                          ("right", "Right controller")):
            state = self.headset.get(key) or {}
            if state.get("percent") is not None:
                out.append(Battery(key, name, state["percent"], bool(state.get("charging"))))
        for path, device in self.devices.items():
            def get(name, default, device=device):
                value = device.get_cached_property(name)
                return default if value is None else value.unpack()
            own, state = get("PowerSupply", False), get("State", 0)
            if get("Type", LINE_POWER) == LINE_POWER or own and not get("IsPresent", False) or \
                    not state and not get("Percentage", 0):
                continue
            out.append(Battery(path, "PC" if own else get("Model", ""), get("Percentage", 0),
                               state in CHARGING, own, WARNS.get(get("WarningLevel", 0), 0)))
        return out

    def at_the_end(self):
        """What UPower does with the PC when its battery is empty."""
        return {"PowerOff": "switches off", "Ignore": "", "": ""}.get(self.critical, "goes to sleep")

    # --- power mode -------------------------------------------------------------

    def _mode_property(self, name, default):
        value = self.profiles.get_cached_property(name) if self.profiles else None
        return default if value is None else value.unpack()

    def mode(self):
        return self._mode_property("ActiveProfile", "")

    def modes(self):
        have = {p["Profile"] for p in self._mode_property("Profiles", [])}
        return [m for m in MODES if m in have]

    def set_mode(self, mode):
        self.profiles.call("org.freedesktop.DBus.Properties.Set", GLib.Variant("(ssv)", (
            self.profiles.get_interface_name(), "ActiveProfile", GLib.Variant("s", mode))),
            Gio.DBusCallFlags.NONE, 5000, None, None)

    def save(self, low):
        """While the PC's battery is low: power saver, if that is set."""
        if low == self.saving or not self.profiles:
            return
        self.saving = low
        if low and self.settings.get_boolean("power-saver-profile-on-low-battery"):
            def held(proxy, result):
                try:
                    self.cookie = proxy.call_finish(result).unpack()[0]
                except GLib.Error:
                    pass
            self.profiles.call("HoldProfile", GLib.Variant("(sss)", (
                "power-saver", "The battery is low", "dev.atrium.Bar")),
                Gio.DBusCallFlags.NONE, 5000, None, held)
        elif not low and self.cookie is not None:
            self.profiles.call("ReleaseProfile", GLib.Variant("(u)", (self.cookie,)),
                               Gio.DBusCallFlags.NONE, 5000, None, None)
            self.cookie = None


class Warnings:
    """Says it near where you look when a battery is low and again when it is
    nearly empty, and saves power while the PC's is low."""

    def __init__(self, power, server):
        self.power, self.server, self.told = power, server, {}   # key -> (step, notification)
        power.connect("changed", lambda *_: self.look())
        self.look()

    def look(self):
        found = self.power.batteries()
        for battery in found:
            before, nid = self.told.get(battery.key, (0, 0))
            step = battery.step
            if step > before:
                nid = self.server.tell(*self._words(battery), battery.icon,
                                       step == 2 and (battery.own or battery.key == "headset"), nid)
            elif step < before and not battery.charging and battery.percent < LOW + 3:
                step = before  # (it went up by a percent or two: that's no news)
            elif step < before:
                self.server.dismiss(nid)
                nid = 0
            self.told[battery.key] = step, nid
        self.power.save(any(b.own and b.low for b in found))

    def _words(self, battery):
        whose = {"headset": "Your headset", "left": "Your left controller",
                 "right": "Your right controller"}.get(
                     battery.key, "This PC" if battery.own else battery.name)
        what = "Charge it now." if battery.step == 2 else "Charge it soon."
        if battery.own and battery.step == 2 and self.power.at_the_end():
            what = f"Plug it in now. Soon it {self.power.at_the_end()} by itself."
        return f"{whose} has {battery.percent} percent left", what


class HeadsetLight(rows.Watched):
    """The headset's brightness, in percent; None without a headset. Asked and
    told by adb, in threads of their own."""

    def __init__(self):
        super().__init__()
        self.level, self.timer, self.one = None, 0, threading.Lock()

    @staticmethod
    def _adb(*command):
        try:
            return subprocess.run(["adb", "shell", "settings", *command], capture_output=True,
                                  text=True, timeout=5).stdout
        except (OSError, subprocess.SubprocessError):
            return ""

    def ask(self):
        def work():
            now = self._adb("get", "system", "screen_brightness").strip()
            if not self.timer:
                self.level = round(int(now) / 2.55) if now.isdigit() else None
            GLib.idle_add(self.touch)
        threading.Thread(target=work, daemon=True).start()

    def set(self, percent):
        """While you drag only the newest value is sent, four times a second."""
        self.level = max(5, percent)

        def work():
            with self.one:
                self._adb("put", "system", "screen_brightness", str(round(self.level * 2.55)))

        def send():
            self.timer = 0
            threading.Thread(target=work, daemon=True).start()
            return False
        self.timer = self.timer or GLib.timeout_add(250, send)


class KeyboardLight(rows.Watched):
    """The light under a laptop's keys; most is 0 without one."""

    def __init__(self):
        super().__init__()
        self.level = self.most = 0
        self.proxy = None

        def ready(_source, result):
            try:
                self.proxy = Gio.DBusProxy.new_for_bus_finish(result)
            except GLib.Error:
                return
            self.proxy.connect("g-signal", self._signal)
            self._ask("GetMaxBrightness", "most")
            self._ask("GetBrightness", "level")
        Gio.DBusProxy.new_for_bus(
            Gio.BusType.SYSTEM, Gio.DBusProxyFlags.NONE, None, "org.freedesktop.UPower",
            "/org/freedesktop/UPower/KbdBacklight", "org.freedesktop.UPower.KbdBacklight", None,
            ready)

    def _ask(self, method, name):
        def got(proxy, result):
            try:
                setattr(self, name, proxy.call_finish(result).unpack()[0])
            except GLib.Error:
                return
            self.touch()
        self.proxy.call(method, None, Gio.DBusCallFlags.NONE, 3000, None, got)

    def _signal(self, _proxy, _sender, signal, params):
        if signal == "BrightnessChanged":
            self.level = params.unpack()[0]
            self.touch()

    def set(self, level):
        self.level = level
        self.proxy.call("SetBrightness", GLib.Variant("(i)", (level,)),
                        Gio.DBusCallFlags.NONE, 3000, None, None)
