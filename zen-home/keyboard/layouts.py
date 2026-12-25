"""The keys of the on-screen keyboard: GNOME's own layouts, one for each
language, and its emoji."""
import json

from gi.repository import Gio, GLib

RESOURCE = "/usr/share/gnome-shell/gnome-shell-osk-layouts.gresource"
KINDS = {"number": "number", "pin": "digits", "digits": "digits", "phone": "phone"}
# where each group of emoji starts, and its sign (as in GNOME Shell)
GROUPS = (("grinning face", "🙂"), ("selfie", "👍"), ("monkey face", "🌷"),
          ("grapes", "🍴"), ("globe showing Europe-Africa", "✈️"), ("jack-o-lantern", "🏃"),
          ("muted speaker", "🔔"), ("ATM sign", "❤️"), ("chequered flag", "🚩"))


def load(name):
    try:
        data = Gio.Resource.load(RESOURCE).lookup_data(
            f"/org/gnome/shell/osk-layouts/{name}.json", Gio.ResourceLookupFlags.NONE)
        return json.loads(data.get_data())
    except (GLib.Error, ValueError):  # ge.json isn't valid in GNOME 50
        return None


def levels(source, kind="text"):
    """{level: (mode, rows)} for a layout of Settings > Keyboard ("de+neo")
    and the kind of text box (as in zen-text-input.json)."""
    names = [KINDS.get(kind), source, source.partition("+")[0], "us"]
    if source.startswith("us") and kind in ("email", "url"):
        names.insert(0, kind)
    layout = next(filter(None, map(load, filter(None, names))))
    return {level["level"]: (level.get("mode", "default"), level["rows"])
            for level in layout["levels"]}


def emoji():
    """[(sign, [[emoji, its skin tones...], ...])], one for each group."""
    starts, groups = dict(GROUPS), []
    for one in load("emoji") or ():
        if one["name"] in starts:
            groups.append((starts[one["name"]], []))
        char = one["char"]
        if len(char) == 1 and char < "\U0001f000":
            char += "\ufe0f"  # the picture, not the sign
        if "skin tone" in one["name"]:
            groups[-1][1][-1].append(char)
        else:
            groups[-1][1].append([char])
    return groups
