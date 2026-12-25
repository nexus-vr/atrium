"""The menu for empty space: a right click (stick press) where there is nothing, in the room or
on the desktop's shelf (desk/zen-desk). What GNOME has when you right-click the desktop."""
import os
import sys

from common import HOME, GLib, Gtk, Panel, bar, open_app, spawn

sys.path.append(os.path.join(HOME, "desk"))
import files  # noqa: E402


def shelf(show):
    if show:
        os.makedirs(os.path.dirname(files.SHOWN), exist_ok=True)
        open(files.SHOWN, "w").close()
    elif os.path.exists(files.SHOWN):
        os.remove(files.SHOWN)


class Menu(Panel):
    def __init__(self, app):
        super().__init__(app, "Desktop menu", 260)
        self.box.set_spacing(2)
        clipboard, away = self.get_clipboard(), not os.path.exists(files.SHOWN)
        parts = [[("New folder…", lambda: NewFolder(app).present()),
                  ("Paste", lambda: files.paste(clipboard))],
                 [("Open in Files", lambda: open_app(files.FOLDER.get_uri())),
                  ("Open in terminal",
                   lambda: spawn("xdg-terminal-exec", "--dir=" + files.FOLDER.get_path()))],
                 [("Change room…", lambda: bar("open", "display")),
                  ("Change background…", lambda: app.on_settings("background")),
                  ("Show the desktop" if away else "Hide the desktop", lambda: shelf(away))],
                 [("Settings", app.on_settings)]]
        for number, part in enumerate(parts):
            if number:
                line = Gtk.Separator()
                line.add_css_class("panel-sep")
                self.box.append(line)
            for text, run in part:
                button = Gtk.Button(label=text)
                button.get_child().set_xalign(0)
                button.add_css_class("panel-item")
                button.connect("clicked", lambda *_, run=run: (run(), self.close()))
                self.box.append(button)
                if text == "Paste":
                    paste = button

        def looked(*_):  # it is ours to see as soon as the menu has the keyboard
            paste.set_sensitive(files.can_paste(clipboard))
        clipboard.connect("notify::formats", looked)
        looked()
        # (later: a window closed while it is closing takes the next one along, in GTK 4.22)
        self.connect("notify::is-active", lambda *_: self.is_active() or GLib.idle_add(self.close))


class NewFolder(Panel):
    def __init__(self, app):
        super().__init__(app, "New folder", 380)
        self.label("New folder", "panel-title")
        name = Gtk.Entry(text="New Folder")
        name.connect("activate", self.create)
        self.box.append(name)
        self.name = name
        self.buttons(("Cancel", "", self.close), ("Create", "panel-primary", self.create))
        name.grab_focus()

    def create(self, *_):
        if self.name.get_text():
            files.files("CreateFolder", "ss", files.FOLDER.get_uri(), self.name.get_text())
            self.close()


def start(desktop_service):
    global shell
    shell = desktop_service


WORDS = {"desktop-menu": lambda: shell.panel("desktop-menu", lambda: Menu(shell))}
