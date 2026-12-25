import power
from indicators import Sign, follow


def create(bar):
    """While it isn't the usual one."""
    sign = Sign(lambda: bar.open_tab("quick"))

    def show():
        mode = bar.power.mode()
        sign.say(f"power-profile-{mode}-symbolic",
                 f"Power mode: {power.MODES.get(mode, mode)}" if mode not in ("", "balanced") else "")
    follow(bar.power, show)
    return sign
