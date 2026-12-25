import access
from indicators import Sign, follow


def create(bar):
    """Which switches are on; always there if you want it so."""
    sign = Sign(lambda: bar.open_tab("access"))

    def show():
        on = bar.access.on()
        sign.say(access.ICON, "Accessibility: " + ", ".join(on) if on else
                 "Accessibility settings" if bar.access.always() else "")
    follow(bar.access, show)
    return sign
