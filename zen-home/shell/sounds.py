"""Event sounds: play("bell"), by their names in the theme chosen in Settings > Sound."""
import ctypes
from concurrent.futures import ThreadPoolExecutor

from common import Gio

settings = Gio.Settings.new("org.gnome.desktop.sound")
worker = ThreadPoolExecutor(1)  # the first one waits for the sound server
ca, context = ctypes.CDLL("libcanberra.so.0"), ctypes.c_void_p()


def play(name):
    if settings.get_boolean("event-sounds"):
        worker.submit(_play, name, settings.get_string("theme-name"))


def _play(name, theme):
    if not context:
        ca.ca_context_create(ctypes.byref(context))
        ca.ca_context_set_driver(context, b"pulse")  # never past the headset, to the sound card
    ca.ca_context_change_props(context, b"canberra.xdg-theme.name", theme.encode(), None)
    ca.ca_context_play(context, 0, b"event.id", name.encode(), None)
