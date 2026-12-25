"""Airplane mode, by its key: Wi-Fi, mobile data and Bluetooth go off, and the second time back
to how they were."""
from bus import SYSTEM, call, properties, write
from common import GLib, osd

NM = ("org.freedesktop.NetworkManager", "/org/freedesktop/NetworkManager",
      "org.freedesktop.NetworkManager")
ADAPTER = "org.bluez.Adapter1"
before = {}  # which radios were on, when they were all switched off


def _look(done):
    """done({radio: is it on?}): NetworkManager's two and every Bluetooth adapter's path."""
    def networks(there):
        radios = {key: there[key] for key in ("WirelessEnabled", "WwanEnabled") if key in there}

        def adapters(answer, _error):
            for path, interfaces in (answer[0] if answer else {}).items():
                if ADAPTER in interfaces:
                    radios[path] = interfaces[ADAPTER]["Powered"]
            done(radios)
        call(SYSTEM, "org.bluez", "/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects",
             done=adapters)
    properties(SYSTEM, *NM, networks)


def _switch(radio, on):
    on = GLib.Variant("b", on)
    if radio.startswith("/"):
        write(SYSTEM, "org.bluez", radio, ADAPTER, "Powered", on)
    else:
        write(SYSTEM, *NM, radio, on)


def airplane():
    def looked(radios):
        if not radios:
            return
        # (mobile data counts as on in a PC that has none)
        flying = not any(on for radio, on in radios.items() if radio != "WwanEnabled")
        if not flying:
            before.clear()
            before.update(radios)
        nothing = not any(on for radio, on in before.items() if radio != "WwanEnabled")
        for radio in radios:
            _switch(radio, flying and (nothing or before.get(radio, True)))
        osd("network-wireless-signal-excellent-symbolic" if flying else "airplane-mode-symbolic",
            "Airplane mode off" if flying else "Airplane mode on")
    _look(looked)


def start(_shell):
    pass


WORDS = {"airplane": airplane}
