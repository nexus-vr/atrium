"""Sound: volumes, speakers and microphones, through GNOME's own library for
it (Gvc, which comes with GNOME Shell), so nothing waits for a command."""
import gi
from gi.repository import Gio, Gtk

import rows

gi.require_version("GIRepository", "3.0")
from gi.repository import GIRepository  # noqa: E402

_repository = GIRepository.Repository.dup_default()
_repository.prepend_search_path("/usr/lib/gnome-shell")
_repository.prepend_library_path("/usr/lib/gnome-shell")
gi.require_version("Gvc", "1.0")
from gi.repository import Gvc  # noqa: E402

STEP = 5


class Sound(rows.Watched):
    """The devices in use and their volumes. Everywhere: source=True is the
    microphone, else the speakers."""

    def __init__(self):
        super().__init__()
        self.control = Gvc.MixerControl(name="Atrium")
        self.devices = {False: {}, True: {}}   # id -> Gvc.MixerUIDevice
        self.current = {False: None, True: None}
        self.settings = Gio.Settings.new("org.gnome.desktop.sound")
        self.settings.connect("changed", self.touch)
        for kind, source in (("output", False), ("input", True)):
            look_up = getattr(self.control, f"lookup_{kind}_id")
            self.control.connect(f"{kind}-added", lambda _c, i, s=source, f=look_up: (
                self.devices[s].__setitem__(i, f(i)), self.touch()))
            self.control.connect(f"{kind}-removed", lambda _c, i, s=source: (
                self.devices[s].pop(i, None), self.touch()))
            self.control.connect(f"active-{kind}-update", lambda _c, i, s=source: (
                self.current.__setitem__(s, i), self.touch()))
        for signal in ("state-changed", "default-sink-changed", "default-source-changed",
                       "stream-added", "stream-removed", "stream-changed"):
            self.control.connect(signal, self.touch)
        self.control.open()

    def stream(self, source=False):
        return (self.control.get_default_source() if source
                else self.control.get_default_sink())

    def level(self, source=False):
        """Percent, None if there is no such device."""
        stream = self.stream(source)
        return stream and round(100 * stream.get_volume() / self.control.get_vol_max_norm())

    def muted(self, source=False):
        stream = self.stream(source)
        return stream is not None and stream.get_is_muted()

    def most(self):
        return 150 if self.settings.get_boolean("allow-volume-above-100-percent") else 100

    def set_level(self, percent, source=False):
        stream = self.stream(source)
        if stream is None:
            return
        percent = max(0, min(self.most(), percent))
        stream.set_volume(int(self.control.get_vol_max_norm() * percent / 100))
        if stream.get_is_muted() == (percent > 0):
            stream.change_is_muted(percent == 0)
        stream.push_volume()

    def switch_mute(self, source=False):
        stream = self.stream(source)
        if stream is None:
            return
        if stream.get_is_muted() and not stream.get_volume():
            self.set_level(25, source)  # unmuting nothing would stay silent
        else:
            stream.change_is_muted(not stream.get_is_muted())

    def icon(self, source=False):
        level = 0 if self.muted(source) else min(self.level(source) or 0, 100)
        name = "microphone-sensitivity" if source else "audio-volume"
        return f"{name}-{('muted', 'low', 'medium', 'high')[-(-level * 3 // 100)]}-symbolic"

    def says(self, source=False):
        level = self.level(source)
        if level is None:
            return "Microphone: none" if source else "Volume: no speakers"
        what = "Microphone" if source else "Volume"
        return f"{what} muted" if self.muted(source) else f"{what} {level}%"

    def choose(self, device, source=False):
        (self.control.change_input if source else self.control.change_output)(
            self.devices[source][device])

    def listed(self, source=False):
        """For rows.Rows: the devices to choose from."""
        found = []
        for i, device in self.devices[source].items():
            name, origin = device.get_description() or "", device.get_origin() or ""
            found.append((i, {"name": f"{name} – {origin}" if origin else name,
                              "icon": (device.get_icon_name() or "audio-card") + "-symbolic",
                              "on": i == self.current[source]}))
        return sorted(found, key=lambda f: f[1]["name"].casefold())


class Level(rows.Slider):
    """A volume: mute button and slider."""

    def __init__(self, sound, source=False):
        name = "microphone" if source else "volume"
        super().__init__(Gtk.Button(tooltip_text=f"Mute the {name}"), name.capitalize(),
                         lambda percent: sound.set_level(percent, source))
        self.face.connect("clicked", lambda *_: sound.switch_mute(source))

        def show(*_):
            self.face.set_icon_name(sound.icon(source))
            self.fill(0 if sound.muted(source) else sound.level(source),
                      100 if source else sound.most())
        sound.connect("changed", show)
        show()


def page(bar, sound):
    """The Control Center's Sound tab."""
    popover = bar._page("sound", "Sound")
    box = bar._menu_box(popover, "Sound")
    lists = {}
    for source, title in ((False, "Output"), (True, "Input")):
        label = Gtk.Label(label=title, xalign=0)
        label.add_css_class("qs-subtitle")
        box.append(label)
        box.append(Level(sound, source))
        lists[source] = rows.Rows(lambda i, s=source: rows.Row(lambda: sound.choose(i, s)))
        box.append(lists[source])

    def fill(*_):
        lists[False].fill(sound.listed(), "No speakers")
        lists[True].fill(sound.listed(True), "No microphone")
    sound.connect("changed", fill)
    fill()
    for widget in bar._settings_row(popover, "Sound settings…", "sound"):
        box.append(widget)
