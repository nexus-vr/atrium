"""What you chose in Settings (Multitasking, Ubuntu Desktop) and Tweaks about windows, workspaces and
hiding the bar goes to Zen, at login and when it changes: each key by its own name
(zen/zns/include/zns/settings.h). What you didn't choose is as in Ubuntu: Zen knows that by itself,
while the settings only do if the desktop's name has "ubuntu" in it."""
from common import control
from keys import TILING, _settings

FOLLOW = {
    "org.gnome.desktop.wm.preferences": (
        "button-layout", "action-double-click-titlebar", "action-middle-click-titlebar",
        "action-right-click-titlebar", "mouse-button-modifier", "resize-with-right-button",
        "focus-mode", "auto-raise", "auto-raise-delay", "num-workspaces", "visual-bell"),
    "org.gnome.desktop.lockdown": ("disable-lock-screen",),
    "org.gnome.mutter": ("dynamic-workspaces", "check-alive-timeout"),
    "org.gnome.shell.app-switcher": ("current-workspace-only",),
    "org.gnome.shell.window-switcher": ("current-workspace-only",),
    TILING: ("enable-tiling-popup", "tiling-popup-all-workspace", "enable-raise-tile-group"),
    "org.gnome.shell.extensions.dash-to-dock": ("dock-fixed",),
}
watched = []


def tell(settings, key):
    whose = settings.props.schema_id.rpartition(".")[2] + "-"  # two of them have the same key
    # (what is forbidden is set for everybody, not by you)
    chosen = settings.get_value(key) if key.startswith("disable-") else settings.get_user_value(key)
    control(f"{whose if whose.endswith('switcher-') else ''}{key} "
            + ("" if chosen is None else chosen.print_(False)))


def start(_shell):
    for schema, keys in FOLLOW.items():
        settings, _schema = _settings(schema)
        if settings is None:
            continue
        watched.append(settings)
        for key in keys:
            settings.connect(f"changed::{key}", tell)
            tell(settings, key)


WORDS = {}
