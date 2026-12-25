"""Where the launcher's apps are: in folders (GNOME's, so both desktops have
the same) and in an order of your own (at first GNOME's)."""
import json
import os
import uuid

from gi.repository import Gio, GLib

import apps

ORDER_FILE = os.path.expanduser("~/.config/zen-desktop/app-order.json")
FOLDERS = "org.gnome.desktop.app-folders"


def _directory_name(name):
    """What a .directory file calls itself in your language, or None."""
    file = GLib.KeyFile()
    try:
        file.load_from_data_dirs("desktop-directories/" + name, GLib.KeyFileFlags.NONE)
        return file.get_locale_string("Desktop Entry", "Name", None)
    except GLib.Error:
        return None


def _kinds(info):
    return set(filter(None, (info.get_categories() or "").split(";")))


class Places:
    """changed(): called when folders have changed, here or in GNOME."""

    def __init__(self, changed):
        self.changed, self.infos, self.order = changed, {}, []
        self.names, self.folder_of, self.inside = {}, {}, {}
        self.settings = Gio.Settings.new(FOLDERS)
        self.folders = {}
        self.settings.connect("changed::folder-children", lambda *_: self._look())
        self._look(tell=False)

    def _look(self, tell=True):
        def follow(i):
            folder = Gio.Settings.new_with_path(
                FOLDERS + ".folder", f"/{FOLDERS.replace('.', '/')}/folders/{i}/")
            folder.connect("changed", lambda *_: self.changed())
            return folder
        self.folders = {i: self.folders.get(i) or follow(i)
                        for i in self.settings.get_strv("folder-children")}
        if tell:
            self.changed()

    def sort(self, infos):
        """infos: the installed apps by their id. Fills names (of the folders
        with something in them), folder_of (an app's) and inside (their apps
        in order)."""
        self.infos = infos
        by_name = sorted(infos, key=lambda i: infos[i].get_display_name().casefold())
        self.names, self.folder_of, self.inside = {}, {}, {}
        for i, folder in self.folders.items():
            out, kinds = folder.get_strv("excluded-apps"), set(folder.get_strv("categories"))
            here = [a for a in folder.get_strv("apps") if a in infos]
            here += [a for a in by_name if a not in here and a not in out and kinds & _kinds(infos[a])]
            here = [a for a in here if a not in self.folder_of]
            if here:
                name = folder.get_string("name")
                self.names[i] = (_directory_name(name) if folder.get_boolean("translate")
                                 else None) or name or "Folder"
                self.inside[i] = here
                self.folder_of.update(dict.fromkeys(here, i))
        there = [i for i in self._saved() if i in self.names
                 or i in infos and i not in self.folder_of]
        new = [i for i in [*sorted(self.names, key=lambda i: self.names[i].casefold()), *by_name]
               if i not in there and i not in self.folder_of]
        self.order = there + new if there else sorted(new, key=self._title)

    def _title(self, i):
        return (self.names.get(i) or self.infos[i].get_display_name()).casefold()

    @staticmethod
    def _saved():
        try:
            with open(ORDER_FILE) as file:
                return json.load(file)
        except (OSError, ValueError):
            pass
        source = Gio.SettingsSchemaSource.get_default()
        if not source.lookup("org.gnome.shell", True):
            return []
        pages = Gio.Settings.new("org.gnome.shell").get_value("app-picker-layout").unpack()
        return [i for page in pages for i in sorted(page, key=lambda i: page[i].get("position", 0))]

    # --- changes ------------------------------------------------------------------

    def drop(self, thing, target, how):
        """Puts an app or folder "before" or "after" another one, or an app
        "into" a folder. Into another app: both go into a new folder."""
        if thing == target:
            return
        order = [i for i in self.order if i != thing]
        inside = {i: [a for a in here if a != thing] for i, here in self.inside.items()}
        if how == "into" and target in self.names:
            inside[target].append(thing)
        elif how == "into":
            new = str(uuid.uuid4())
            order[order.index(target)] = new
            inside[new] = [target, thing]
            self.settings.set_strv("folder-children",
                                   self.settings.get_strv("folder-children") + [new])
            shared = sorted(_kinds(self.infos[target]) & _kinds(self.infos[thing]))
            self.rename(new, next(filter(None, (_directory_name(f"{kind}.directory")
                                                for kind in shared)), "Unnamed folder"))
        else:
            row = inside.get(self.folder_of.get(target), order)
            row.insert(row.index(target) + (how == "after"), thing)
        self._write(order, inside)

    def take_out(self, app):
        """Of its folder, to a place beside it."""
        folder, order = self.folder_of[app], list(self.order)
        order.insert(order.index(folder) + 1, app)
        self._write(order, self.inside | {folder: [a for a in self.inside[folder] if a != app]})

    def _write(self, order, inside):
        for i, here in inside.items():
            before = self.inside.get(i, [])
            if here == before:
                continue
            folder = self.folders[i]
            kinds = set(folder.get_strv("categories"))
            # (it can name apps that aren't installed now)
            apart = [a for a in folder.get_strv("apps") if a not in self.infos]
            folder.set_strv("excluded-apps", [
                a for a in folder.get_strv("excluded-apps") if a not in here] + [
                a for a in before if a not in here and kinds & _kinds(self.infos[a])])
            folder.set_strv("apps", here + apart)
            if not (here or apart or kinds):  # an empty folder goes
                self.settings.set_strv("folder-children", [
                    f for f in self.settings.get_strv("folder-children") if f != i])
                for key in ("apps", "name", "translate", "excluded-apps"):
                    folder.reset(key)
        apps.write(ORDER_FILE, order)
        self.changed()

    def rename(self, folder, name):
        self.folders[folder].set_boolean("translate", False)
        self.folders[folder].set_string("name", name)
