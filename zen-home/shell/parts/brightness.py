"""The headset's own brightness (0-255, on a steep curve), by adb. That can take a while, so it
happens in the background; what the key asks for meanwhile adds up."""
import threading

from common import GLib, osd, output

SETTING = ("adb", "shell", "settings")
ROUND = (25, 50, 75, 100)
wanted = []  # steps in percent, or "cycle"
busy = False


def change(step):
    global busy
    wanted.append(step)
    if not busy:
        busy = True
        threading.Thread(target=_work, args=(wanted[:],), daemon=True).start()
        wanted.clear()


def _work(steps):
    level = None
    try:
        level = round(int(output(*SETTING, "get", "system", "screen_brightness")) / 255 * 100)
    except ValueError:
        pass  # no headset
    else:
        for step in steps:
            level = next((r for r in ROUND if r > level), ROUND[0]) if step == "cycle" \
                else max(5, min(100, level + step))
        output(*SETTING, "put", "system", "screen_brightness", str(round(level * 2.55)))
    GLib.idle_add(_done, level)


def _done(level):
    global busy
    busy = False
    if level is not None:
        osd("display-brightness-symbolic", f"{level}%", level)
    if wanted:
        change(wanted.pop())
    return False


def start(_shell):
    pass


WORDS = {"brightness-up": lambda: change(5), "brightness-down": lambda: change(-5),
         "brightness-cycle": lambda: change("cycle")}
