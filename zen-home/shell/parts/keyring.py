"""The questions of the keyring, and of SSH and PGP keys, in Atrium's look: what GNOME Shell
answers under the name org.gnome.keyring.SystemPrompter. (Without us a program of GNOME's does.)

What is typed goes back encrypted, with a key both sides agree on (Gcr.SecretExchange)."""
import gi

from ask import Ask, Field
from bus import SESSION, Object, Refused, call, own, watch
from common import Gio, GLib

gi.require_version("Gcr", "4")
from gi.repository import Gcr  # noqa: E402

PROMPTER = "org.gnome.keyring.internal.Prompter"
INVALID = "org.freedesktop.DBus.Error.InvalidArgs"
shell = None


class Prompt:
    """One program's questions, one after the other: `sender` and `path` are where the answers go."""

    def __init__(self, prompter, sender, path):
        self.prompter, self.sender, self.path = prompter, sender, path
        self.exchange, self.met = Gcr.SecretExchange.new(None), False
        self.there = {}  # what it says of itself: title, message, description ...
        self.kind = ""
        self.box = None
        self.watcher = watch(SESSION, sender, lambda: None, self.stop)

    def reply(self, answer="", password=None):
        """Tells the program: "yes" with the password, "no", or "" when it may begin."""
        text = self.exchange.send(password, -1) if self.met else self.exchange.begin()
        told = {}
        if self.box and self.there.get("choice-label"):
            told["choice-chosen"] = GLib.Variant("b", self.box.tick.get_active())
        if password is not None and self.there.get("password-new"):  # 0: no password at all, which
            told["password-strength"] = GLib.Variant("i", bool(password))  # it asks about once more
        told = {key: GLib.Variant("v", value) for key, value in told.items()}  # (as its library does)
        call(SESSION, self.sender, self.path, PROMPTER + ".Callback", "PromptReady",
             GLib.Variant("(sa{sv}s)", (answer, told, text)),
             lambda _values, error: error and self.stop(), flags=Gio.DBusCallFlags.NO_AUTO_START)

    def show(self, kind, there, exchange):
        self.there.update(there)
        if not self.exchange.receive(exchange):
            raise Refused("Invalid secret exchange received", INVALID)
        self.met, self.kind = True, kind
        there = self.there.get
        warning = there("warning", "")
        if self.box and not there("password-new") and kind == "password":
            self.box.wrong(warning)  # the same question again
            return
        self.close()
        fields = []
        if kind == "password":
            fields = [Field("password", "Password")]
            if there("password-new"):  # (it may be empty)
                fields = [Field("password", "New password", check=lambda _text: ""),
                          Field("again", "Once more", check=lambda text: "" if text
                                == self.box.entries["password"].get_text()
                                else "The two aren't the same.")]
        text = there("description", "")
        unlock = kind == "password" and not there("password-new")
        if unlock and "keyring" in there("title", "").lower():
            text += ("\n\nIf you cancel, programs that keep their passwords there, such as "
                     "Chrome, may sign you out.")
        self.box = Ask(shell, there("message") or there("title") or "Keyring", text.strip(),
                       fields, there("continue-label", "").replace("_", "") or "Continue",
                       self._typed, self._cancelled, warning)
        # Escape is pressed too easily for this one: Chrome forgets its sign-ins for good when
        # it is told that it can't have their key
        self.box.stays = unlock
        self.box.cancel_button.set_label(there("cancel-label", "").replace("_", "") or "Cancel")
        if there("choice-label"):
            self.box.tick.set_label(there("choice-label").replace("_", ""))
            self.box.tick.set_active(there("choice-chosen", False))
            self.box.tick.set_visible(True)
        self.box.present()

    def _typed(self, answers):
        self.reply("yes", answers.get("password", "" if self.kind == "password" else None))

    def _cancelled(self):
        self.reply("no")
        self.box = None

    def close(self):
        box, self.box = self.box, None
        if box:
            box.finish()

    def stop(self):
        """The program is done, or gone."""
        if self.prompter.prompts.pop((self.sender, self.path), None) is None:
            return
        Gio.bus_unwatch_name(self.watcher)
        self.close()
        call(SESSION, self.sender, self.path, PROMPTER + ".Callback", "PromptDone",
             flags=Gio.DBusCallFlags.NO_AUTO_START)
        self.prompter.next()


class Prompter(Object):
    XML = f"""<interface name="{PROMPTER}">
  <method name="BeginPrompting"><arg name="callback" type="o" direction="in"/></method>
  <method name="PerformPrompt">
    <arg name="callback" type="o" direction="in"/>
    <arg name="type" type="s" direction="in"/>
    <arg name="properties" type="a{{sv}}" direction="in"/>
    <arg name="exchange" type="s" direction="in"/>
  </method>
  <method name="StopPrompting"><arg name="callback" type="o" direction="in"/></method>
</interface>"""

    def __init__(self):
        super().__init__("/org/gnome/keyring/Prompter")
        self.prompts = {}  # (sender, path) -> Prompt; only the first may ask, the others wait
        self.asking = None
        own("org.gnome.keyring.SystemPrompter")

    def next(self):
        """The next program may ask."""
        if self.asking is None or self.asking not in self.prompts.values():
            self.asking = next(iter(self.prompts.values()), None)
            if self.asking:
                self.asking.reply()

    def BeginPrompting(self, callback, sender):
        if (sender, callback) in self.prompts:
            raise Refused("Already begun prompting for this prompt callback", INVALID)
        self.prompts[sender, callback] = Prompt(self, sender, callback)
        GLib.idle_add(lambda: self.next() and False)  # after this call has been answered

    def PerformPrompt(self, callback, kind, there, exchange, sender):
        prompt = self.prompts.get((sender, callback))
        if prompt is None or prompt is not self.asking:
            raise Refused("Not begun prompting for this prompt callback", INVALID)
        prompt.show(kind, there, exchange)

    def StopPrompting(self, callback, sender):
        prompt = self.prompts.get((sender, callback))
        if prompt:
            prompt.stop()


def start(app):
    global shell
    shell = app
    app.keyring = Prompter()


WORDS = {}
