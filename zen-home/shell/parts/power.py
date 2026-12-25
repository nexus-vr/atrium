"""The PC's own buttons for power, suspend and hibernate.

logind switches the PC off at once when its power button is pressed. While this part holds its
locks for the three buttons they only come here, as shortcuts; when the desktop service ends,
logind has them back."""
from bus import LOGIND, SYSTEM, inhibit, sleep, watch
from common import Gio

settings = Gio.Settings.new("org.gnome.settings-daemon.plugins.power")
lock = None  # the file that holds the buttons


def _hold():
    def got(file):
        global lock
        lock = file
    inhibit("handle-power-key:handle-suspend-key:handle-hibernate-key", "Atrium asks first",
            "block", got)


def pressed(shell):
    """The power button: what Settings > Power says."""
    action = settings.get_string("power-button-action")
    if action == "interactive":
        shell.end("poweroff", ask=True)
    elif action != "nothing":
        sleep(action.capitalize())


def start(shell):
    WORDS["power"] = lambda: pressed(shell)
    watch(SYSTEM, LOGIND[0], _hold)


WORDS = {"suspend": sleep, "hibernate": lambda: sleep("Hibernate")}
