from indicators import Sign, follow


def create(bar):
    """While something is connected, as in GNOME."""
    sign = Sign(lambda: bar.open_tab("devices"))

    def show():
        linked = [name + (f" {charge}%" if charge is not None else "")
                  for _path, name, _icon, on, charge in bar.bluetooth.devices() if on]
        sign.say("bluetooth-active-symbolic", "Bluetooth: " + " · ".join(linked) if linked else "")
    follow(bar.bluetooth, show)
    return sign
