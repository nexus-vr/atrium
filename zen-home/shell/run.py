"""Run a command (Alt+F2)."""
import os
import shlex
import shutil

from common import OPEN, Gdk, Gio, GLib, Gtk, Panel, fill, spawn

HISTORY = os.path.join(GLib.get_user_state_dir(), "zen", "commands")
MOST, SHOWN = 200, 4


def history():
    """The commands so far, the newest last."""
    try:
        with open(HISTORY) as file:
            return file.read().splitlines()
    except OSError:
        return []


def remember(text):
    lines = [line for line in history() if line != text][1 - MOST:] + [text]
    os.makedirs(os.path.dirname(HISTORY), exist_ok=True)
    with open(HISTORY + ".new", "w", opener=lambda *a: os.open(*a, 0o600)) as file:
        file.write("\n".join(lines) + "\n")
    os.replace(HISTORY + ".new", HISTORY)


def ending(word):
    """How it goes on, as far as all the commands, or files, that begin like it agree."""
    folder, start = os.path.split(word)
    folders = [os.path.expanduser(folder)] if folder else [*os.get_exec_path(),
                                                           os.path.expanduser("~")]
    names = []
    for folder in folders:
        try:
            names += [name for name in os.listdir(folder) if name.startswith(start)]
        except OSError:
            pass
    return os.path.commonprefix(names)[len(start):]


class RunDialog(Panel):
    """A command, an app's name, a file or an address. The last ones are listed, and Up and Down go
    through all of them; Tab completes a word; Ctrl+Enter runs it in a terminal."""

    def __init__(self, app):
        super().__init__(app, "Run", 460)
        self.label("Run a command", "panel-title")
        self.entry = Gtk.Entry(placeholder_text="A command, app, file or web address")
        self.entry.connect("activate", lambda *_: self.go())
        self.entry.connect("changed", lambda *_: self._typed())
        keys = Gtk.EventControllerKey(propagation_phase=Gtk.PropagationPhase.CAPTURE)
        keys.connect("key-pressed", self._pressed)
        self.entry.add_controller(keys)
        self.box.append(self.entry)
        self.error = self.label("", "panel-error")
        self.last = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=2)
        self.box.append(self.last)
        *_, self.button = self.buttons(("Cancel", "", self.close), ("Run", "panel-primary", self.go))
        self.before = history()
        self.place, self.typed = len(self.before), ""
        self._typed()
        self.entry.grab_focus()

    def _typed(self):
        text = self.entry.get_text()
        self.error.set_visible(False)
        fill(self.last, [self._row(line) for line in reversed(self.before)
                         if line.startswith(text) and line != text][:SHOWN])

    def _row(self, line):
        label = Gtk.Label(label=line, xalign=0, ellipsize=3)
        button = Gtk.Button(child=label, focus_on_click=False)
        button.add_css_class("panel-item")
        button.connect("clicked", lambda *_: (self._write(line), self.go()))
        return button

    def _write(self, text):
        self.entry.set_text(text)
        self.entry.set_position(-1)

    def _pressed(self, _controller, keyval, _code, state):
        if keyval in (Gdk.KEY_Up, Gdk.KEY_Down):
            place = self.place + (1 if keyval == Gdk.KEY_Down else -1)
            if 0 <= place <= len(self.before):
                if self.place == len(self.before):
                    self.typed = self.entry.get_text()
                self.place = place
                self._write([*self.before, self.typed][place])
        elif keyval == Gdk.KEY_Tab:
            text = self.entry.get_text()
            self._write(text + (ending(text.split(" ")[-1]) if text else ""))
        elif keyval in (Gdk.KEY_Return, Gdk.KEY_KP_Enter) and state & Gdk.ModifierType.CONTROL_MASK:
            self.go(terminal=True)
        else:
            return False
        return True

    def go(self, terminal=False):
        text = self.entry.get_text().strip()
        if not text or not self.button.get_sensitive():
            return
        remember(text)
        try:
            words = shlex.split(text)
        except ValueError:
            words = text.split()
        if terminal:
            spawn("xdg-terminal-exec", *words)
        elif shutil.which(words[0]) and not os.path.isdir(words[0]):
            spawn(*words)
        else:
            self._open(text)
            return
        self.close()

    def _open(self, text):
        """An app by its name, a file or an address."""
        self.button.set_sensitive(False)
        launcher = Gio.SubprocessLauncher(flags=Gio.SubprocessFlags.STDOUT_SILENCE
                                          | Gio.SubprocessFlags.STDERR_PIPE)
        launcher.unsetenv("GDK_DEBUG")
        launcher.set_cwd(os.path.expanduser("~"))

        def ended(process, result):
            _ok, _out, problem = process.communicate_utf8_finish(result)
            if process.get_successful():
                self.close()
                return
            print(f"zen-shell: run: {problem.strip()}", flush=True)
            self.button.set_sensitive(True)
            self.error.set_label(f"Nothing called “{text}” was found")
            self.error.set_visible(True)
        launcher.spawnv([OPEN, text]).communicate_utf8_async(None, None, ended)
