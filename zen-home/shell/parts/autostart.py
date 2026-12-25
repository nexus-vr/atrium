"""The list of programs that ask to start when you log in: none does until it has a tick here."""
from autostart import CHOSEN, apps, read, write
from common import GLib, Gtk, Panel, app_row, notify

ICON = "preferences-desktop-apps-symbolic"
shell = None


class List(Panel):
    def __init__(self):
        super().__init__(shell, "Start with Atrium", 460, cancel=self._seen)
        self.apps, self.chosen = apps(), read(CHOSEN)
        self.label("Start with Atrium", "panel-title")
        self.label("These programs ask to start when you log in. The ones with a tick do."
                   if self.apps else "No program asks to start when you log in.")
        started = set(self.chosen.get("start", ()))
        for name, info in sorted(self.apps.items(), key=lambda app: app[1].get_display_name()):
            icon = info.get_icon()
            self._tick(app_row(info.get_display_name(), icon.to_string() if icon else "",
                               info.get_description() or info.get_executable()),
                       name in started, self._start, name)
        line = Gtk.Separator()
        line.add_css_class("panel-sep")
        self.box.append(line)
        self._tick(app_row("Apps that were open", "view-restore-symbolic",
                           "They come back after you log out or restart."),
                   bool(self.chosen.get("reopen")), self._reopen)
        self.buttons(("Done", "panel-primary", self.close))[0].grab_focus()

    def _tick(self, row, on, changed, *more):
        tick = Gtk.CheckButton(child=row, active=on, focus_on_click=False)
        tick.connect("toggled", lambda *_: changed(tick.get_active(), *more))
        self.box.append(tick)

    def _start(self, on, name):
        self.chosen["start"] = sorted(set(self.chosen.get("start", ())) - {name}
                                      | ({name} if on else set()))
        write(CHOSEN, self.chosen)

    def _reopen(self, on):
        self.chosen["reopen"] = on
        write(CHOSEN, self.chosen)

    def _seen(self):
        self.chosen["seen"] = sorted(self.apps)
        write(CHOSEN, self.chosen)


def show():
    shell.panel("autostart", List)


def new():
    """Says once that there are some you haven't been asked about."""
    seen = read(CHOSEN).get("seen", ())
    names = [info.get_display_name() for name, info in apps().items() if name not in seen]
    if names:
        notify(f"{', '.join(names)} {'asks' if len(names) == 1 else 'ask'} to start when you log in",
               "Nothing starts until you have chosen it.", ICON, (("default", "Choose"),),
               lambda _action: show())
    return False


def start(app):
    global shell
    shell = app
    GLib.timeout_add_seconds(5, new)


WORDS = {"autostart": show}
