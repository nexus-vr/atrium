"""The box that asks for passwords and the like: networks, drives, the keyring, administrator
rights. What is typed goes to whoever asked and nowhere else: not to a file, a log, a command
line or a notification."""
from collections import namedtuple

from bus import forbidden
from common import Gtk, Panel

# check(text): what is wrong with it, or ""; without a check it only mustn't be empty
Field = namedtuple("Field", "key label value hidden check", defaults=("", True, None))


class Ask(Panel):
    """done({key: text}) when it is sent, cancelled() when it is closed without. After done() the
    box is still there: close it with finish(), or wrong(text) lets the user try again."""
    stays = False  # True: only the button cancels it, not Escape

    def __init__(self, app, title, text="", fields=(), go="Continue", done=None, cancelled=None,
                 error=""):
        super().__init__(app, title, 420, cancel=cancelled)
        self.done, self.entries, self.checks, self.waiting = done, {}, {}, False
        self.label(title, "panel-title")
        self.text = self.label(text)
        self.text.set_visible(bool(text))
        self.above = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, visible=False)  # for a list
        self.box.append(self.above)
        self.fields = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        self.box.append(self.fields)
        self.tick = Gtk.CheckButton(visible=False, focus_on_click=False)
        self.box.append(self.tick)
        self.error = self.label("", "panel-error")
        self.say(error)
        self.cancel_button, self.go_button = self.buttons(
            ("Cancel", "", self._cancel), (go, "panel-primary", self.send))
        self.ask(fields)

    def ask(self, fields):
        """Asks for these instead."""
        while self.fields.get_first_child():
            self.fields.remove(self.fields.get_first_child())
        self.entries, self.checks = {}, {}
        for field in fields:
            if field.label:
                label = Gtk.Label(label=field.label, xalign=0)
                label.add_css_class("panel-text")
                self.fields.append(label)
            entry = Gtk.PasswordEntry(show_peek_icon=not forbidden("show-password")) \
                if field.hidden else Gtk.Entry()
            entry.set_text(field.value)
            entry.connect("activate", self._entered)
            self.fields.append(entry)
            self.entries[field.key] = entry
            self.checks[field.key] = field.check
        self._focus()

    def _focus(self):
        """The keyboard goes to the first field that is empty."""
        next((e for e in self.entries.values() if not e.get_text()), self.go_button).grab_focus()

    def _entered(self, entry):
        """Enter: on to the next field, or off it goes."""
        entries = list(self.entries.values())
        after = entries[entries.index(entry) + 1:]
        if after and not after[0].get_text():
            after[0].grab_focus()
        else:
            self.send()

    def say(self, text):
        self.error.set_label(text)
        self.error.set_visible(bool(text))

    def send(self):
        """(The button stays as it is while it can't be pressed: a ray that rests on it wouldn't
        notice when it can be again.)"""
        if self.waiting:
            return
        answers = {key: entry.get_text() for key, entry in self.entries.items()}
        for key, check in self.checks.items():
            wrong = check(answers[key]) if check else ""
            if wrong or not (check or answers[key]):
                self.say(wrong)
                text = self.entries[key].get_delegate()
                text.grab_focus_without_selecting()
                text.set_position(-1)
                return
        self.say("")
        self.waiting = True
        self.done(answers)

    def wrong(self, text):
        """Empties the passwords and says what was wrong."""
        self.waiting = False
        self.say(text)
        for entry in self.entries.values():
            if isinstance(entry, Gtk.PasswordEntry):
                entry.set_text("")
        self._focus()

    def _closing(self, *_):
        return self.stays or super()._closing()

    def _cancel(self):
        self.stays = False
        self.close()

    def finish(self):
        """Closes it; nobody is told that it was cancelled."""
        self.on_cancel, self.stays = None, False
        self.close()
