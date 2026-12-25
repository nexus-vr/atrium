"""Microphone, camera and location, while somebody uses them. When it begins
it is said once near where you look: the bar can be out of view."""
from gi.repository import Gtk

from indicators import Sign, follow


def create(bar):
    box = Gtk.Box()
    kinds = (("microphone", "microphone-sensitivity-high-symbolic", "the microphone",
              lambda: bar.open_tab("sound")),
             ("camera", "camera-web-symbolic", "the camera", lambda: bar.settings("privacy")),
             ("location", "find-location-symbolic", "your location", lambda: bar.settings("privacy")))
    signs, before = {}, {}
    for kind, _icon, _what, press in kinds:
        signs[kind] = Sign(press, "warm")
        before[kind] = []
        box.append(signs[kind])

    def show():
        for kind, icon, what, _press in kinds:
            users = getattr(bar.privacy, kind)
            users = ["An app"] if users is True else users or []
            muted = kind == "microphone" and bar.sound.muted(True)
            signs[kind].say("microphone-sensitivity-muted-symbolic" if muted else icon,
                            f"{', '.join(users)} {'use' if len(users) > 1 else 'uses'} {what}"
                            if users else "")
            new = [user for user in users if user not in before[kind] + ["Atrium"]]
            before[kind] = users
            if new and not muted:
                bar.osd.say(icon, f"{new[0]} uses {what}")
    follow(bar.privacy, show)
    bar.sound.connect("changed", lambda *_: show())
    return box
