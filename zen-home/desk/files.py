"""The desktop folder. What changes files is done by Files, GNOME's own program: it asks before
it replaces something, shows how far it is, and can undo it."""
import os

from gi.repository import Gio, GLib

FOLDER = Gio.File.new_for_path(
    GLib.get_user_special_dir(GLib.UserDirectory.DIRECTORY_DESKTOP) or GLib.get_home_dir())
SHOWN = os.path.expanduser("~/.config/zen-desktop/show-desk")  # the shelf is there while this is
COPIED = "x-special/gnome-copied-files"  # what Files puts on the clipboard: "cut" or "copy", URIs


def call(name, interface, method, signature, *args):
    Gio.bus_get_sync(Gio.BusType.SESSION, None).call(
        name, "/" + interface.replace(".", "/"), interface, method, GLib.Variant(signature, args),
        None, Gio.DBusCallFlags.NONE, -1, None, None)


def files(method, signature="", *args):
    call("org.gnome.Nautilus", "org.gnome.Nautilus.FileOperations2", method,
         f"({signature}a{{sv}})", *args, {})


def properties(uris):
    call("org.freedesktop.FileManager1", "org.freedesktop.FileManager1", "ShowItemProperties",
         "(ass)", uris, "")


def can_paste(clipboard):
    formats = clipboard.get_formats()
    return formats.contain_mime_type(COPIED) or formats.contain_mime_type("text/uri-list")


def paste(clipboard):
    """What was cut or copied goes to the desktop."""
    memory = Gio.MemoryOutputStream.new_resizable()

    def coming(_clipboard, result):
        try:
            stream, _kind = clipboard.read_finish(result)
        except GLib.Error:
            return  # nothing there
        memory.splice_async(stream, Gio.OutputStreamSpliceFlags.CLOSE_TARGET,
                            GLib.PRIORITY_DEFAULT, None, whole)

    def whole(*_):
        lines = memory.steal_as_bytes().get_data().decode().splitlines()
        uris = [line for line in lines if ":/" in line]
        if lines[:1] == ["cut"]:
            files("MoveURIs", "ass", uris, FOLDER.get_uri())
            clipboard.set_content(None)  # they aren't there any more
        elif uris:
            files("CopyURIs", "ass", uris, FOLDER.get_uri())
    clipboard.read_async([COPIED, "text/uri-list"], GLib.PRIORITY_DEFAULT, None, coming)
