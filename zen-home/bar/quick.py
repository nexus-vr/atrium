"""Quick settings, GNOME's grid of switches: Wi-Fi, Bluetooth, power mode,
night light, dark style, Do Not Disturb, airplane mode, keep awake, VPN;
volume, microphone and brightness; screenshot, settings, lock and power;
apps that run without a window."""
import subprocess

from gi.repository import Gio, GLib, Gtk

import apps
import atrium_theme
import power
import rows
import sound

CSS = """
.quick-tile { background-color: var(--fill); border: 1.5px solid transparent; border-radius: 16px;
  color: #fafafa; transition: background-color var(--move) var(--ease), border-color var(--move) var(--ease); }
.quick-tile.on { background-color: var(--sky); border-color: rgba(26, 24, 22, 0.55); }
.quick-press, .quick-more { background: transparent; border: none; box-shadow: none; color: #fafafa;
  border-radius: 14px; min-height: 48px; padding: 0 13px; }
.quick-press:hover, .quick-more:hover { background: var(--fill-hover); }
.quick-more { min-width: 38px; padding: 0; }
.quick-tile.on image, .quick-tile.on label { color: var(--on-pastel); }
.quick-name { font-size: 14px; font-weight: 500; }
.quick-detail { font-size: 13px; color: #a3a3a3; }
.quick-tile.on .quick-detail { opacity: 0.75; }
.battery { font-size: 13px; color: #d4d4d4; padding: 2px 4px; }
.battery.low { color: #f87171; }
"""
RFKILL = "org.gnome.SettingsDaemon.Rfkill"
BACKGROUND = "org.freedesktop.background.Monitor"


class Tile(Gtk.Box):
    """A switch with its state. more: opens what there is to choose from."""

    def __init__(self, icon, name, press, more=None):
        super().__init__(hexpand=True)
        self.add_css_class("quick-tile")
        row = Gtk.Box(spacing=10)
        self.icon = Gtk.Image.new_from_icon_name(icon)
        row.append(self.icon)
        texts = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, valign=Gtk.Align.CENTER)
        title = Gtk.Label(label=name, xalign=0)
        title.add_css_class("quick-name")
        self.detail = Gtk.Label(xalign=0, ellipsize=3, max_width_chars=16, visible=False)
        self.detail.add_css_class("quick-detail")
        texts.append(title)
        texts.append(self.detail)
        row.append(texts)
        self.button = Gtk.Button(child=row, hexpand=True)
        self.button.add_css_class("quick-press")
        self.button.connect("clicked", lambda *_: press())
        self.append(self.button)
        if more:
            arrow = Gtk.Button(icon_name="go-next-symbolic", tooltip_text=f"More: {name}")
            arrow.add_css_class("quick-more")
            arrow.connect("clicked", lambda *_: more())
            self.append(arrow)

    def state(self, on, detail="", icon=None):
        for widget in (self, self.button):
            (widget.add_css_class if on else widget.remove_css_class)("on")
        self.detail.set_label(detail)
        self.detail.set_visible(bool(detail))
        if icon:
            self.icon.set_from_icon_name(icon)


class Airplane(rows.Watched):
    """Every radio off, and back on as it was. GNOME's helper does it when it
    runs (gsd-rfkill), else they are switched one by one."""

    def __init__(self, network, bluetooth):
        super().__init__()
        self.helper, self.were_on = None, None
        self.radios = (
            (lambda: network.devices(2), network.radio, network.set_radio),
            (bluetooth.there, bluetooth.powered, bluetooth.set_powered),
            (lambda: network.devices(8), lambda: network.radio("wwan"),
             lambda on: network.set_radio(on, "Wwan")))
        for radio in (network, bluetooth):
            radio.connect("changed", self.touch)

        def ready(_source, result):
            try:
                self.helper = Gio.DBusProxy.new_for_bus_finish(result)
            except GLib.Error:
                return
            self.helper.connect("g-properties-changed", self.touch)
            self.helper.connect("notify::g-name-owner", self.touch)
        Gio.DBusProxy.new_for_bus(
            Gio.BusType.SESSION, Gio.DBusProxyFlags.DO_NOT_AUTO_START, None, RFKILL,
            "/org/gnome/SettingsDaemon/Rfkill", RFKILL, None, ready)

    def _helped(self):
        return self.helper is not None and self.helper.get_name_owner() is not None

    def on(self):
        if self._helped():
            value = self.helper.get_cached_property("AirplaneMode")
            return value is not None and value.unpack()
        here = [on() for there, on, _set in self.radios if there()]
        return bool(here) and not any(here)

    def switch(self):
        on = not self.on()
        if self._helped():
            self.helper.call("org.freedesktop.DBus.Properties.Set", GLib.Variant("(ssv)", (
                RFKILL, "AirplaneMode", GLib.Variant("b", on))),
                Gio.DBusCallFlags.NONE, 5000, None, None)
            return
        if on:
            self.were_on = [there() and is_on() for there, is_on, _set in self.radios]
        for i, (there, is_on, set_on) in enumerate(self.radios):
            if there() and is_on() == on and (on or self.were_on is None or self.were_on[i]):
                set_on(not on)


class Background(rows.Rows):
    """Apps that run without a window (the portal knows): press shows one,
    the cross ends it."""

    def __init__(self, close_menu):
        super().__init__(self._row)
        self.close_menu, self.proxy = close_menu, None
        self.set_visible(False)

        def ready(_source, result):
            try:
                self.proxy = Gio.DBusProxy.new_for_bus_finish(result)
            except GLib.Error:
                return
            self.proxy.connect("g-properties-changed", lambda *_: self.show_apps())
            self.show_apps()
        Gio.DBusProxy.new_for_bus(
            Gio.BusType.SESSION, Gio.DBusProxyFlags.DO_NOT_AUTO_START, None, BACKGROUND,
            "/org/freedesktop/background/monitor", BACKGROUND, None, ready)

    def _row(self, app_id):
        return BackgroundRow(lambda: (self.close_menu(), apps.start(apps.info(app_id))),
                             lambda: self._end(app_id))

    def _end(self, app_id):
        """As GNOME does: the app's own "quit"; Flatpaks without one are ended."""
        name = app_id.removesuffix(".desktop")

        def done(bus, result):
            try:
                bus.call_finish(result)
            except GLib.Error:
                try:
                    subprocess.Popen(["flatpak", "kill", name], stderr=subprocess.DEVNULL)
                except OSError:
                    pass
        self.proxy.get_connection().call(
            name, "/" + name.replace(".", "/").replace("-", "_"), "org.freedesktop.Application",
            "ActivateAction", GLib.Variant("(sava{sv})", ("quit", [], {})), None,
            Gio.DBusCallFlags.NONE, 5000, None, done)

    def show_apps(self):
        value = self.proxy.get_cached_property("BackgroundApps")
        found = {}
        for app in value.unpack() if value else ():
            info = apps.info(app.get("app_id", "") + ".desktop")
            if info:
                found[info.get_id()] = {"name": info.get_display_name(),
                                        "gicon": info.get_icon(), "says": app.get("message", "")}
        self.fill(sorted(found.items(), key=lambda f: f[1]["name"].casefold()))
        self.set_visible(bool(found))


class BackgroundRow(Gtk.Box):
    def __init__(self, press, end):
        super().__init__(spacing=4)
        box = Gtk.Box(spacing=10)
        self.icon = Gtk.Image(pixel_size=22)
        box.append(self.icon)
        texts = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        self.name, self.says = Gtk.Label(xalign=0, ellipsize=3), Gtk.Label(xalign=0, ellipsize=3)
        self.says.add_css_class("quick-detail")
        texts.append(self.name)
        texts.append(self.says)
        box.append(texts)
        show = Gtk.Button(child=box, hexpand=True)
        show.add_css_class("menu-item")
        show.connect("clicked", lambda *_: press())
        self.append(show)
        cross = Gtk.Button(icon_name="window-close-symbolic", tooltip_text="End it",
                           valign=Gtk.Align.CENTER)
        cross.add_css_class("row-end")
        cross.connect("clicked", lambda *_: end())
        self.append(cross)

    def fill(self, name, gicon, says):
        self.name.set_label(name)
        self.icon.set_from_gicon(gicon or Gio.ThemedIcon.new("application-x-executable"))
        self.says.set_label(says)
        self.says.set_visible(bool(says))


class Quick(Gtk.Box):
    """bar: the bar's window (its services, menus and power words)."""

    def __init__(self, bar):
        super().__init__(orientation=Gtk.Orientation.VERTICAL, spacing=8)
        self.add_css_class("qs")
        self.network, self.bluetooth, self.power = bar.network, bar.bluetooth, bar.power
        self.login, self.airplane = bar.login, bar.airplane
        self.banners = Gio.Settings.new("org.gnome.desktop.notifications")
        self.night = Gio.Settings.new("org.gnome.settings-daemon.plugins.color")
        self.other_mode = "power-saver"   # what the tile switches to
        self.batteries = Gtk.FlowBox(selection_mode=Gtk.SelectionMode.NONE, column_spacing=8,
                                     max_children_per_line=4, can_focus=False)
        self.append(self.batteries)
        grid = Gtk.Grid(column_spacing=6, row_spacing=6, column_homogeneous=True)
        self.tiles = {}
        for i, (key, icon, name, press, more) in enumerate((
                ("wifi", "network-wireless-symbolic", "Wi-Fi",
                 lambda: self.network.set_radio(not self.network.radio()),
                 lambda: bar.open_tab("wifi")),
                ("bluetooth", "bluetooth-active-symbolic", "Bluetooth",
                 lambda: self.bluetooth.set_powered(not self.bluetooth.powered()),
                 lambda: bar.open_tab("devices")),
                ("mode", "power-profile-balanced-symbolic", "Power mode", self._mode,
                 lambda: self.modes.set_visible(not self.modes.get_visible())),
                ("night", "night-light-symbolic", "Night Light",
                 lambda: self._flip(self.night, "night-light-enabled"), None),
                ("dark", "weather-clear-night-symbolic", "Dark style", bar.other_look, None),
                ("dnd", "notifications-disabled-symbolic", "Do Not Disturb",
                 lambda: self._flip(self.banners, "show-banners"), None),
                ("airplane", "airplane-mode-symbolic", "Airplane mode", self.airplane.switch,
                 None),
                ("awake", "preferences-desktop-screensaver-symbolic", "Keep awake",
                 self.login.switch_awake, None),
                ("vpn", "network-vpn-symbolic", "VPN", self._vpn,
                 lambda: bar.open_tab("wifi")))):
            tile = self.tiles[key] = Tile(icon, name, press, more)
            grid.attach(tile, i % 2, i // 2, 1, 1)
        self.tiles["wifi"].button.set_tooltip_text("Wi-Fi")
        self.append(grid)
        self.modes = rows.Rows(lambda mode: rows.Row(lambda: self.power.set_mode(mode)))
        self.modes.set_visible(False)
        self.append(self.modes)
        self.append(sound.Level(bar.sound))
        self.append(sound.Level(bar.sound, True))
        self.light, self.keys = power.HeadsetLight(), power.KeyboardLight()
        self.sliders = {}
        for light, icon, tip in ((self.light, "display-brightness-symbolic", "Headset brightness"),
                                 (self.keys, "keyboard-brightness-symbolic", "Keyboard light")):
            slider = self.sliders[light] = rows.Slider(Gtk.Image(icon_name=icon), tip, light.set)
            slider.set_visible(False)
            self.append(slider)
        foot = Gtk.Box(spacing=6, homogeneous=True)
        for icon, tip, press in (
                ("camera-photo-symbolic", "Screenshot", lambda: apps.desktop("screenshot-ui")),
                ("preferences-system-symbolic", "Settings", lambda: apps.desktop("settings")),
                ("system-lock-screen-symbolic", "Lock", lambda: apps.desktop("lock")),
                ("system-switch-user-symbolic", "Switch user",
                 lambda: apps.desktop("switch-user")),
                ("system-shutdown-symbolic", "Power", None)):
            button = Gtk.Button(icon_name=icon, tooltip_text=tip)
            button.add_css_class("qs-icon")
            if press is None:
                button.connect("clicked", lambda *_: bar.open_tab("power"))
            else:
                button.connect("clicked", lambda _b, p=press: (bar.control.popdown(), p()))
            foot.append(button)
            if tip == "Lock":
                self.connect("map", lambda _s, b=button: b.set_visible(not apps.forbidden("lock-screen")))
            if tip == "Switch user":
                button.set_visible(False)
                self._ask_users(button)
        self.append(foot)
        self.append(Background(bar.control.popdown))

        for thing in (self.network, self.bluetooth, self.power, self.login, self.airplane,
                      self.light, self.keys):
            thing.connect("changed", lambda *_: self.get_mapped() and self.fill())
        self.banners.connect("changed::show-banners", lambda *_: self.fill())
        self.night.connect("changed::night-light-enabled", lambda *_: self.fill())
        # (atrium_theme sets this when the look has changed)
        Gtk.Settings.get_default().connect("notify::gtk-application-prefer-dark-theme",
                                           lambda *_: self.fill())
        self.fill()
        self.light.ask()

    @staticmethod
    def _ask_users(button):
        """Only with somebody to switch to."""
        def got(bus, result):
            try:
                button.set_visible(len(bus.call_finish(result).unpack()[0]) > 1)
            except GLib.Error:
                pass
        Gio.bus_get(Gio.BusType.SYSTEM, None, lambda _s, result: Gio.bus_get_finish(result).call(
            "org.freedesktop.Accounts", "/org/freedesktop/Accounts", "org.freedesktop.Accounts",
            "ListCachedUsers", None, None, Gio.DBusCallFlags.NONE, 5000, None, got))

    def opened(self):
        self.modes.set_visible(False)
        self.light.ask()
        self.fill()

    def fill(self):
        tiles = self.tiles
        joined = self.network.joined()
        tiles["wifi"].set_visible(bool(self.network.devices(2)))
        tiles["wifi"].state(self.network.radio(), joined[0].get_id() if joined else "")
        linked = [d for d in self.bluetooth.devices() if d[3]]
        tiles["bluetooth"].set_visible(self.bluetooth.there())
        charge = linked[0][4] if len(linked) == 1 else None
        tiles["bluetooth"].state(self.bluetooth.powered(),
                                 f"{len(linked)} connected" if len(linked) > 1 else
                                 linked[0][1] + (f" · {charge}%" if charge is not None else "")
                                 if linked else "")
        mode = self.power.mode()
        if mode not in ("", "balanced"):
            self.other_mode = mode
        tiles["mode"].set_visible(bool(mode))
        tiles["mode"].state(mode != "balanced", power.MODES.get(mode, mode),
                            f"power-profile-{mode or 'balanced'}-symbolic")
        self.modes.fill([(m, {"name": power.MODES[m], "icon": f"power-profile-{m}-symbolic",
                              "on": m == mode}) for m in self.power.modes()])
        tiles["night"].state(self.night.get_boolean("night-light-enabled"))
        tiles["dark"].state(atrium_theme.is_dark())
        tiles["dnd"].state(not self.banners.get_boolean("show-banners"))
        tiles["airplane"].state(self.airplane.on())
        tiles["awake"].state(self.login.awake is not None, ", ".join(self.login.others))
        uuid, vpn = self.network.vpn()
        tiles["vpn"].set_visible(uuid is not None)
        if uuid:
            tiles["vpn"].state(vpn["on"], vpn["detail"] or vpn["name"])
        self.sliders[self.light].set_visible(self.light.level is not None)
        self.sliders[self.light].fill(self.light.level)
        self.sliders[self.keys].set_visible(self.keys.most > 0)
        self.sliders[self.keys].fill(self.keys.level, max(self.keys.most, 1))
        self.batteries.remove_all()
        batteries = self.power.batteries()
        for battery in batteries:
            box = Gtk.Box(spacing=6)
            box.add_css_class("battery")
            if battery.low:
                box.add_css_class("low")
            box.append(Gtk.Image.new_from_icon_name(battery.icon))
            box.append(Gtk.Label(label=f"{battery.name} {battery.percent}%"))
            self.batteries.append(box)
        self.batteries.set_visible(bool(batteries))

    # --- switches -------------------------------------------------------------------

    @staticmethod
    def _flip(settings, key):
        settings.set_boolean(key, not settings.get_boolean(key))

    def _mode(self):
        self.power.set_mode("balanced" if self.power.mode() != "balanced" else self.other_mode)

    def _vpn(self):
        uuid, vpn = self.network.vpn()
        if uuid:
            self.network.set_vpn(uuid, not vpn["on"])
