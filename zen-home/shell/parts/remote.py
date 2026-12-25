"""Settings > System > Remote Desktop > Desktop Sharing: while it is switched on, GNOME's server and
our side of it (portal/zen-remote) run. The bar's sign ends a visit and shuts the door, and so does
saying no to somebody."""
import os

from common import HOME, Gio, GLib, notify, spawn

SETTINGS = "org.gnome.desktop.remote-desktop.rdp"
# the computers that you let in for good (portal/zen-remote)
FRIENDS = os.path.join(GLib.get_user_config_dir(), "zen-desktop", "remote-computers")
WORDS = {}
door = None  # our side, while somebody could come in


def follow(*_):
    global door
    if not switch.get_boolean("enable"):
        if door:
            door.terminate()
            door = None
        if os.path.exists(FRIENDS):
            os.remove(FRIENDS)
    elif not door:
        door = spawn("setpriv", "--pdeathsig", "TERM", os.path.join(HOME, "portal", "zen-remote"))
        GLib.io_add_watch(os.pidfd_open(door.pid), GLib.PRIORITY_DEFAULT, GLib.IOCondition.IN,
                          shut, door)
        # Settings starts it when you switch it on; at login only GNOME's session would
        spawn("systemctl", "--user", "start", "gnome-remote-desktop.service")


def shut(fd, _condition, which):
    """You pressed the sign or said no (or it broke)."""
    global door
    os.close(fd)
    which.wait()
    if which is door:
        door = None
        notify("Remote desktop is closed", "Nobody can connect until you open it again.",
               "preferences-desktop-remote-desktop-symbolic", [("open", "Open again")], follow)
    return False


def start(_shell):
    global switch
    if not Gio.SettingsSchemaSource.get_default().lookup(SETTINGS, True):
        return  # GNOME's server isn't installed
    switch = Gio.Settings.new(SETTINGS)
    switch.connect("changed::enable", follow)
    follow()
