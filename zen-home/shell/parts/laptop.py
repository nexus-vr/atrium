"""Keys that laptops have: the light under the keyboard, and the touchpad's switch."""
from bus import SYSTEM, call
from common import GLib, osd, settings

LIGHT = ("org.freedesktop.UPower", "/org/freedesktop/UPower/KbdBacklight",
         "org.freedesktop.UPower.KbdBacklight")
before = None  # the light's level when it was switched off


def light(way):
    """up, down or toggle."""
    def most(answer, _error):
        if not answer or answer[0] < 1:
            return  # no such light
        top = answer[0]

        def now(answer, _error):
            global before
            level = answer[0] if answer else 0
            if way == "toggle":
                before, new = (level, 0) if level else (before, before or top)
            else:
                step = max(1, round(top / 10))
                new = max(0, min(top, level + (step if way == "up" else -step)))
            call(SYSTEM, *LIGHT, "SetBrightness", GLib.Variant("(i)", (new,)))
            percent = round(new / top * 100)
            osd("keyboard-brightness-symbolic", f"{percent}%", percent)
        call(SYSTEM, *LIGHT, "GetBrightness", done=now)
    call(SYSTEM, *LIGHT, "GetMaxBrightness", done=most)


def touchpad(way):
    """on, off or toggle."""
    there = settings("org.gnome.desktop.peripherals.touchpad")
    on = there.get_string("send-events") == "disabled" if way == "toggle" else way == "on"
    there.set_string("send-events", "enabled" if on else "disabled")
    osd("input-touchpad-symbolic" if on else "touchpad-disabled-symbolic",
        f"Touchpad {'on' if on else 'off'}")


def start(_shell):
    pass


WORDS = {"keyboard-light": light, "touchpad": touchpad}
