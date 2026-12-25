"""Who uses the microphone, the camera and your location now: PipeWire's
streams (told by pw-dump as they change) and GeoClue."""
import json
import subprocess
import threading
import time

from gi.repository import Gio, GLib

import rows

GEOCLUE = "org.freedesktop.GeoClue2"
# programs that listen only to show how loud it is
METERS = {"org.gnome.VolumeControl", "org.PulseAudio.pavucontrol"}


class Privacy(rows.Watched):
    def __init__(self):
        super().__init__()
        self.things = {}    # PipeWire's nodes, clients and links by number: their properties
        self.microphone, self.camera, self.location = [], [], False
        threading.Thread(target=self._watch, daemon=True).start()

        def ready(_source, result):
            try:
                self.geoclue = Gio.DBusProxy.new_for_bus_finish(result)
            except GLib.Error:
                return
            for signal in ("g-properties-changed", "notify::g-name-owner"):
                self.geoclue.connect(signal, self._look)
            self._look()
        Gio.DBusProxy.new_for_bus(
            Gio.BusType.SYSTEM, Gio.DBusProxyFlags.DO_NOT_AUTO_START, None, GEOCLUE,
            "/org/freedesktop/GeoClue2/Manager", GEOCLUE + ".Manager", None, ready)

    def _look(self, *_):
        value = self.geoclue.get_cached_property("InUse")
        self.location = bool(value and value.unpack() and self.geoclue.get_name_owner())
        self.touch()

    def _watch(self):
        """(In a thread of its own.)"""
        while True:
            try:
                with subprocess.Popen(["pw-dump", "--monitor"], text=True, stdin=subprocess.DEVNULL,
                                      stdout=subprocess.PIPE, stderr=subprocess.DEVNULL) as process:
                    lines = []
                    for line in process.stdout:
                        lines.append(line)
                        if line == "]\n":
                            GLib.idle_add(self._take, json.loads("".join(lines)))
                            lines = []
            except FileNotFoundError:
                return
            except (OSError, ValueError):
                pass
            GLib.idle_add(self._take, None)
            time.sleep(5)  # PipeWire will be back

    def _take(self, changed):
        """changed: some objects, None if PipeWire has ended."""
        if changed is None:
            self.things = {}
        for thing in changed or ():
            info = thing.get("info")
            if info is None:
                self.things.pop(thing["id"], None)
            elif thing.get("type", "").endswith((":Node", ":Client", ":Link")):
                self.things[thing["id"]] = info | info.get("props", {})
        now = (self._users("media.class", "Audio/Source"), self._users("media.role", "Camera"))
        if now != (self.microphone, self.camera):
            self.microphone, self.camera = now
            self.touch()

    def _users(self, key, value):
        """The names of the programs that take from such a source."""
        out = set()
        for link in list(self.things.values()):
            if link.get("state") != "active" or "link.input.node" not in link:
                continue
            source = self.things.get(link["link.output.node"], {})
            stream = self.things.get(link["link.input.node"], {})
            client = self.things.get(stream.get("client.id"), {})
            if (source.get(key) or "").startswith(value) and \
                    (stream.get("media.class") or "").startswith("Stream/Input") and \
                    not METERS & {stream.get("application.id"), client.get("application.id")}:
                out.add(self._name(stream, client))
        return sorted(out)

    @staticmethod
    def _name(stream, client):
        pid = client.get("application.process.id")
        try:  # Atrium listens by pw-record, which its voice service started
            with open(f"/proc/{pid}/stat") as file:
                parent = file.read().rpartition(")")[2].split()[1]
            with open(f"/proc/{parent}/cmdline") as file:
                if "/voice/zen-" in file.read():
                    return "Atrium"
        except (OSError, IndexError):
            pass
        name = client.get("application.name") or stream.get("application.name") or "An app"
        return name.removesuffix(" input")  # (Chrome's)
