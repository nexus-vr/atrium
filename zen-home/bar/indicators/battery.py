"""Batteries: a laptop's all the time; the headset's, the controllers' and
those of connected devices when they are low."""
from indicators import Sign, follow


def create(bar):
    sign = Sign(lambda: bar.open_tab("quick"))

    def show():
        every = bar.power.batteries()
        low = sorted((b for b in every if b.low), key=lambda b: b.percent)
        shown = low or [b for b in every if b.own]
        (sign.add_css_class if low else sign.remove_css_class)("red")
        sign.say(shown[0].icon if shown else "", " · ".join(
            f"{b.name} {b.percent}%" for b in shown), f"{shown[0].percent}%" if shown else "")
    follow(bar.power, show)
    return sign
