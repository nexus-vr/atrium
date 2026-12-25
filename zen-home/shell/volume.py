"""The volume keys, through the sound library that GNOME uses (Gvc), so that nothing waits for a
command; and its question what you have plugged in."""
import gi

from bus import Object, own
from common import Gtk, Panel, osd, settings, spawn

gi.require_version("GIRepository", "3.0")
from gi.repository import GIRepository  # noqa: E402

_repository = GIRepository.Repository.dup_default()
_repository.prepend_search_path("/usr/lib/gnome-shell")
_repository.prepend_library_path("/usr/lib/gnome-shell")
gi.require_version("Gvc", "1.0")
from gi.repository import Gvc  # noqa: E402

DEVICES = {"headphones": (Gvc.HeadsetPortChoice.HEADPHONES, "audio-headphones-symbolic"),
           "headset": (Gvc.HeadsetPortChoice.HEADSET, "audio-headset-symbolic"),
           "microphone": (Gvc.HeadsetPortChoice.MIC, "audio-input-microphone-symbolic")}


class Volume:
    def __init__(self, shell):
        self.shell = shell
        self.settings = settings("org.gnome.desktop.sound")
        self.control = Gvc.MixerControl(name="Atrium's keys")
        self.control.connect("audio-device-selection-needed", self._plugged)
        self.control.open()
        self.asks = Selection(self)

    def step(self, percent):
        """Louder or quieter by so much, as GNOME does it: "down" never unmutes, and "up" does only
        that if there is a volume."""
        stream = self.control.get_default_sink()
        if stream is None:
            return
        full, now, muted = self.control.get_vol_max_norm(), stream.get_volume(), stream.get_is_muted()
        step = full * abs(percent) / 100
        if percent < 0:
            new, mute = max(0, now - step), muted or now <= step
        else:
            most = self.control.get_vol_max_amplified() \
                if self.settings.get_boolean("allow-volume-above-100-percent") else full
            new, mute = now if muted and now else max(now, min(most, now + step)), False
        if mute != muted:
            stream.change_is_muted(mute)
        if stream.set_volume(round(new)):
            stream.push_volume()
        self._show(round(100 * new / full), mute)

    def mute(self):
        stream = self.control.get_default_sink()
        if stream is not None:
            muted = not stream.get_is_muted()
            stream.change_is_muted(muted)
            self._show(round(100 * stream.get_volume() / self.control.get_vol_max_norm()), muted)

    def mute_microphone(self):
        stream = self.control.get_default_source()
        if stream is not None:
            muted = not stream.get_is_muted()
            stream.change_is_muted(muted)
            osd(f"microphone-sensitivity-{'muted' if muted else 'high'}-symbolic",
                f"Microphone {'off' if muted else 'on'}")

    @staticmethod
    def _show(level, muted):
        strength = "muted" if muted or not level else ("low", "medium", "high")[min(2, level // 34)]
        osd(f"audio-volume-{strength}-symbolic", "Muted" if muted else f"{level}%",
            0 if muted else level)

    # --- "what did you plug in?" ---------------------------------------------------

    def _plugged(self, control, number, ask, choices):
        """The socket can't tell what it is."""
        self.close()
        names = [name for name, (flag, _icon) in DEVICES.items() if choices & int(flag)]
        if ask:
            self.ask(names, lambda name: control.set_headset_port(number, DEVICES[name][0]))

    def ask(self, names, chosen):
        if len(names) > 1 and "plugged" not in self.shell.open_panels:
            self.shell.panel("plugged", lambda: Plugged(self.shell, names, chosen))

    def close(self):
        if "plugged" in self.shell.open_panels:
            self.shell.open_panels["plugged"].close()


class Plugged(Panel):
    def __init__(self, app, names, chosen):
        super().__init__(app, "What did you plug in?", 420)
        self.label("What did you plug in?", "panel-title")
        row = Gtk.Box(spacing=8, homogeneous=True)
        self.box.append(row)
        for name in names:
            face = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=8, margin_top=16,
                           margin_bottom=16)
            face.append(Gtk.Image(icon_name=DEVICES[name][1], pixel_size=48))
            face.append(Gtk.Label(label=name.capitalize()))
            button = Gtk.Button(child=face)
            button.add_css_class("panel-button")
            button.connect("clicked", lambda _b, name=name: (self.close(), chosen(name)))
            row.append(button)
        self.buttons(("Sound settings", "", lambda: (
            self.close(), spawn("gnome-control-center", "sound"))), ("Cancel", "", self.close))


class Selection(Object):
    """GNOME's name for the question, for a program that asks it."""
    XML = """<interface name="org.gnome.Shell.AudioDeviceSelection">
      <method name="Open"><arg type="as" direction="in"/></method><method name="Close"/>
      <signal name="DeviceSelected"><arg type="s"/></signal></interface>"""

    def __init__(self, volume):
        super().__init__("/org/gnome/Shell/AudioDeviceSelection")
        self.volume = volume
        own("org.gnome.Shell.AudioDeviceSelection")

    def Open(self, names, sender):
        self.volume.ask([name for name in names if name in DEVICES],
                        lambda name: self.tell("DeviceSelected", "(s)", name, to=sender))

    def Close(self):
        self.volume.close()
