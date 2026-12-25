"""Who sees or records something: the bar's sign, and the word that ends it
(stop-sharing:PID, or all). Whoever shares writes zen-sharing.json itself
(portal/sharing.py); what died without a word is taken out here."""
import os
import sys

import atrium_theme
import capture
from common import HOME, Gio, GLib, bar

sys.path.append(os.path.join(HOME, "portal"))
import sharing  # noqa: E402

watched = set()


def stop(pid=None):
    for entry in sharing.read():
        if pid in (None, str(entry["pid"])):
            os.kill(entry["pid"], entry["signal"])


def record():
    """The bar's red button and Ctrl+Shift+Alt+R: ends what runs, or asks what
    to record."""
    if sharing.read():
        stop()
    else:
        shell.capture.show(video=True)


def look(*_):
    entries = sharing.read()
    bar("recording", "on" if entries else "off")
    for pid in {entry["pid"] for entry in entries} - watched:
        watched.add(pid)

        def gone(fd=None, _condition=None, pid=pid):
            if fd is not None:
                os.close(fd)
            watched.discard(pid)
            sharing.remove(pid)
            return False
        try:
            GLib.io_add_watch(os.pidfd_open(pid), GLib.PRIORITY_DEFAULT, GLib.IOCondition.IN, gone)
        except ProcessLookupError:
            gone()


def start(desktop_service):
    global monitor, shell
    shell = desktop_service
    atrium_theme.use_css(capture.CSS)
    monitor = Gio.File.new_for_path(sharing.PATH).monitor_file(
        Gio.FileMonitorFlags.WATCH_MOVES, None)
    monitor.connect("changed", look)
    look()


WORDS = {"stop-sharing": stop, "record": record}
