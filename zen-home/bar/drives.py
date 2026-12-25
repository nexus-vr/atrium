"""The drives and the wastebasket at the dock's end, those that are wanted in
the settings of Ubuntu's dock. Drop files on the wastebasket to delete them."""
import threading

from gi.repository import Gdk, Gio, GLib, Gtk

import app_menu
import icon
import rows

TRASH = "trash:///"
MOST = 3
SETTINGS = app_menu.settings("org.gnome.shell.extensions.dash-to-dock")
WHAT = {"show-trash": True, "show-mounts": True, "show-mounts-only-mounted": True,
        "show-mounts-network": False}


def wanted(what):
    return SETTINGS.get_boolean(what) if SETTINGS else WHAT[what]


def why(error):
    return "Something still uses it." if error.matches(
        Gio.io_error_quark(), Gio.IOErrorEnum.BUSY) else error.message


class Drives(rows.Kept):
    def __init__(self, dock):
        super().__init__(self._icon, spacing=2)
        self.dock, self.full, self.volumes, self.monitor, self.soon = dock, False, {}, None, 0
        self.trash = Gio.File.new_for_uri(TRASH)
        # (the first question starts gvfs's services: that can take a while)
        threading.Thread(target=self._start, daemon=True).start()

    def _start(self):
        monitor, watch = Gio.VolumeMonitor.get(), None
        try:
            watch = self.trash.monitor_directory(Gio.FileMonitorFlags.NONE, None)
        except GLib.Error as error:
            print(f"zen-bar: no wastebasket: {error.message}", flush=True)

        def ready():
            self.monitor, self.watch = monitor, watch
            for thing in ("mount", "volume"):
                for change in ("added", "removed", "changed"):
                    monitor.connect(f"{thing}-{change}", self.look)
            if watch:
                watch.connect("changed", self.look)
            for what in WHAT if SETTINGS else ():
                SETTINGS.connect(f"changed::{what}", self.look)
            self.look()
            return False
        GLib.idle_add(ready)

    def look(self, *_):
        """A moment later: a thousand files are often deleted at once."""
        def ask():
            self.soon = 0
            self.trash.query_info_async("trash::item-count", Gio.FileQueryInfoFlags.NONE,
                                        GLib.PRIORITY_DEFAULT, None, counted)
            return False

        def counted(trash, result):
            try:
                self.full = trash.query_info_finish(result).get_attribute_uint32(
                    "trash::item-count") > 0
            except GLib.Error:
                pass
            self.show_all()
        if self.monitor and not self.soon:
            self.soon = GLib.timeout_add(200, ask)

    def show_all(self):
        self.volumes = {}
        for volume in self.monitor.get_volumes() if wanted("show-mounts") else ():
            mount = volume.get_mount()
            if mount and (mount.is_shadowed() or not (mount.can_eject() or mount.can_unmount())) \
                    or not mount and (wanted("show-mounts-only-mounted") or not volume.can_mount()) \
                    or not wanted("show-mounts-network") and volume.get_identifier("class") == "network":
                continue
            self.volumes[volume.get_identifier("unix-device") or volume.get_name()] = volume
        size = self.dock.size
        items = [(key, {"name": volume.get_name(), "icon": volume.get_icon(), "size": size,
                        "windows": [{}] if volume.get_mount() else ()})
                 for key, volume in self.volumes.items()][:MOST]
        if wanted("show-trash") and self.watch:
            items.append((TRASH, {  # (the two pictures are hard to tell apart from here: a dot, too)
                "name": "Wastebasket", "size": size, "windows": [{}] if self.full else (),
                "icon": Gio.ThemedIcon.new("user-trash-full" if self.full else "user-trash")}))
        self.fill(items)

    def _icon(self, key):
        button = icon.Icon(lambda: self.open(key), lambda: self._menu(button, key))
        if key == TRASH:
            drop = Gtk.DropTarget.new(Gdk.FileList, Gdk.DragAction.COPY)
            drop.connect("enter", lambda *_: button.css("into", True) or Gdk.DragAction.COPY)
            drop.connect("leave", lambda *_: button.css("into", False))
            drop.connect("drop", lambda _t, files, _x, _y: button.css("into", False)
                         or self._throw(files.get_files()))
            button.add_controller(drop)
        return button

    def _menu(self, button, key):
        menu = self.dock.menu()
        menu.item("Open", lambda: self.open(key))
        volume = self.volumes.get(key)
        if volume and volume.get_mount():
            menu.item("Eject", lambda: self.eject(volume))
        elif key == TRASH and self.full:
            menu.item("Empty…", lambda: self._sure(button), "destructive")
        menu.open_on(button)

    # --- what they do ---------------------------------------------------------------

    def _tell(self, title, text=""):
        self.dock.server.tell(title, text, "drive-removable-media-symbolic")

    def open(self, key):
        volume = self.volumes.get(key)
        if volume is None or volume.get_mount():
            app_menu.show_folder(volume.get_mount().get_root().get_uri() if volume else TRASH)
            return

        def done(_volume, result):
            try:
                volume.mount_finish(result)
            except GLib.Error as error:
                if not error.matches(Gio.io_error_quark(), Gio.IOErrorEnum.FAILED_HANDLED):
                    self._tell(f"Couldn't open {volume.get_name()}", error.message)
                return
            self.open(key)
        volume.mount(Gio.MountMountFlags.NONE, Gio.MountOperation(), None, done)

    def eject(self, volume):
        name, mount = volume.get_name(), volume.get_mount()
        thing, what = (volume, "eject") if volume.can_eject() else \
            (mount, "eject" if mount.can_eject() else "unmount")

        def done(_thing, result):
            try:
                getattr(thing, f"{what}_with_operation_finish")(result)
            except GLib.Error as error:
                self._tell(f"Couldn't eject {name}", why(error))
                return
            self._tell(f"{name} can be unplugged")
        getattr(thing, f"{what}_with_operation")(
            Gio.MountUnmountFlags.NONE, Gio.MountOperation(), None, done)

    def _throw(self, files):
        def done(file, result):
            try:
                file.trash_finish(result)
            except GLib.Error as error:
                self._tell(f"Couldn't delete {file.get_basename()}", error.message)
        for file in files:
            file.trash_async(GLib.PRIORITY_DEFAULT, None, done)
        return True

    def _sure(self, button):
        menu = self.dock.menu()
        menu.say("Delete everything in it for good?")
        menu.item("Empty the wastebasket", self.empty, "destructive")
        menu.item("Cancel", lambda: None)
        menu.open_on(button)

    def empty(self):
        def work():
            try:
                for info in self.trash.enumerate_children(
                        "standard::name", Gio.FileQueryInfoFlags.NONE, None):
                    self.trash.get_child(info.get_name()).delete(None)
            except GLib.Error as error:
                GLib.idle_add(self._tell, "Couldn't empty the wastebasket", error.message)
        threading.Thread(target=work, daemon=True).start()
