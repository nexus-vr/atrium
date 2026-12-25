"""The password dialog: apps that need administrator rights (installing
software, changing system settings) ask for it here, as in GNOME.

Registers as this session's polkit agent. The password goes straight to
polkit's own helper, which checks it; it is never kept or logged.
"""
import os
import pwd

import gi

gi.require_version("Polkit", "1.0")
gi.require_version("PolkitAgent", "1.0")
from gi.repository import Polkit, PolkitAgent  # noqa: E402

from ask import Ask, Field  # noqa: E402
from bus import SYSTEM, Object, call, properties, watch  # noqa: E402
from common import GLib, Gtk, notify  # noqa: E402

PATH = "/dev/atrium/PolkitAgent"
AUTHORITY = ("org.freedesktop.PolicyKit1", "/org/freedesktop/PolicyKit1/Authority",
             "org.freedesktop.PolicyKit1.Authority")
ERROR = "org.freedesktop.PolicyKit1.Error."
SESSION_OBJECT = ("org.freedesktop.login1", "/org/freedesktop/login1/session/auto",
                  "org.freedesktop.login1.Session")
TRIES = 3


def name_of(uid):
    user = pwd.getpwuid(uid)
    return user.pw_gecos.split(",")[0] or user.pw_name


class Request:
    """One question of polkit's: the box, and polkit's helper, which checks what is typed."""

    def __init__(self, agent, message, cookie, users, invocation):
        self.agent, self.message, self.cookie = agent, message, cookie
        self.users, self.invocation = users, invocation
        self.uid = os.getuid() if os.getuid() in users else users[0]
        self.box = self.session = self.typed = None
        self.asked = False  # the helper waits for the password
        self.tries = 0

    def open(self):
        self.box = Ask(self.agent.app, "Password needed", self.message, self._fields(), "Allow",
                       self._sent, lambda: self.end("Cancelled", "Dismissed"))
        if len(self.users) > 1:  # who allows it?
            names = Gtk.DropDown.new_from_strings([name_of(uid) for uid in self.users])
            names.set_selected(self.users.index(self.uid))
            names.connect("notify::selected", lambda *_: self._as(self.users[names.get_selected()]))
            self.box.above.append(names)
            self.box.above.set_visible(True)
        self._begin()
        self.box.present()

    def _fields(self):
        return [Field("password", f"Password for {name_of(self.uid)}")]

    def _as(self, uid):
        self.uid = uid
        self._stop()
        self.box.ask(self._fields())
        self._begin()

    def _begin(self):
        self.asked = False
        session = self.session = PolkitAgent.Session.new(Polkit.UnixUser.new(self.uid), self.cookie)
        session.connect("request", self._question)
        session.connect("completed", self._completed)
        session.connect("show-error", lambda _s, text: self.box.say(text))
        session.connect("show-info", lambda _s, text: self.box.say(text))
        session.initiate()

    def _stop(self):
        session, self.session = self.session, None
        if session:
            session.cancel()

    def _question(self, _session, prompt, echo):
        self.asked = True
        if "password" not in prompt.lower():  # a code, say
            self.box.ask([Field("password", prompt.strip().rstrip(":"), "", not echo)])
        if self.typed is not None:
            self._answer()

    def _sent(self, answers):
        self.typed = answers["password"]
        if self.asked:
            self._answer()

    def _answer(self):
        self.asked, password, self.typed = False, self.typed, None
        self.tries += 1
        self.session.response(password)

    def _completed(self, session, gained):
        if session is not self.session:
            return
        self.session = None
        if gained:
            self.end()
        elif not self.tries:  # it failed without a question: once more would be the same
            self.end("Failed", "The password can't be checked")
            notify("The password can't be checked", self.message, "dialog-password-symbolic")
        elif self.tries >= TRIES:
            self.end("Failed", "Wrong too often")
            notify("Not allowed", "The password was wrong three times.", "dialog-password-symbolic")
        else:
            self.box.wrong("That didn't work. Try again.")
            self._begin()

    def end(self, error=None, text=""):
        self._stop()
        invocation, self.invocation = self.invocation, None
        if invocation is None:
            return
        if error:
            invocation.return_dbus_error(ERROR + error, text)
        else:
            invocation.return_value(None)
        if self.box:
            self.box.finish()
        self.agent.ended(self)


class Agent(Object):
    XML = """<interface name="org.freedesktop.PolicyKit1.AuthenticationAgent">
  <method name="BeginAuthentication">
    <arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="s" direction="in"/>
    <arg type="a{ss}" direction="in"/><arg type="s" direction="in"/>
    <arg type="a(sa{sv})" direction="in"/>
  </method>
  <method name="CancelAuthentication"><arg type="s" direction="in"/></method>
</interface>"""

    def __init__(self, app):
        super().__init__(PATH, SYSTEM)
        self.app = app
        self.requests = []  # the first one is on show, the others wait
        watch(SYSTEM, AUTHORITY[0], self.register)  # polkit restarts (updates): sign up again

    def register(self):
        session = os.environ.get("XDG_SESSION_ID")
        if session:
            self._sign_up(session)
        else:
            properties(SYSTEM, *SESSION_OBJECT, lambda there: self._sign_up(there.get("Id")))

    @staticmethod
    def _sign_up(session):
        def signed(_answer, error):
            print("zen-shell: " + (f"no password dialog: {error.message}" if error
                                   else "answering password requests"), flush=True)
        subject = ("unix-session", {"session-id": GLib.Variant("s", session or "")})
        call(SYSTEM, *AUTHORITY, "RegisterAuthenticationAgent",
             GLib.Variant("((sa{sv})ss)", (subject, os.environ.get("LANG", "en_US.UTF-8"), PATH)),
             signed)

    def BeginAuthentication(self, _action, message, _icon, _details, cookie, identities):
        users = [there["uid"] for kind, there in identities if kind == "unix-user" and "uid" in there]
        if not users:
            self.invocation.return_dbus_error(ERROR + "Failed", "Nobody here may allow that")
            return self.LATER
        self.requests.append(Request(self, message, cookie, users, self.invocation))
        if len(self.requests) == 1:
            self.requests[0].open()
        return self.LATER

    def CancelAuthentication(self, cookie):
        for request in [r for r in self.requests if r.cookie == cookie]:
            request.end("Cancelled", "Taken back")

    def ended(self, request):
        first = self.requests[0] is request
        self.requests.remove(request)
        if first and self.requests:
            self.requests[0].open()
