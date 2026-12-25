"""Who is in the session and what it may not do now: org.gnome.SessionManager, as GNOME has it.

Apps keep the PC awake (logind hears of it, and so does everybody who asks logind), object before
the session ends, and save their work. The box that asks "Log out?" is the desktop service's
(shell/dialogs.py); it talks to dev.atrium.Session, below."""
import os
import subprocess
import traceback

from bus import (LOGIND, SESSION, SYSTEM, Object, Refused, call, changes, forbidden, hear, inhibit,
                 installed, known, last, notify, own, properties, reason)
from gi.repository import Gio, GLib

NAME, PATH = "org.gnome.SessionManager", "/org/gnome/SessionManager"
LOGOUT, SWITCH, SUSPEND, IDLE, AUTOMOUNT = 1, 2, 4, 8, 16   # what an app may hold up
HELD = {LOGOUT: "shutdown", SUSPEND: "sleep", IDLE: "idle"}  # logind's words for it
CAN = {"yes": 3, "challenge": 2, "inhibited": 1, "inhibitor-blocked": 1}
ENDS = {"restart": "Reboot", "poweroff": "PowerOff"}        # logind's; "logout" ends Zen
WAIT, SAVE = 2000, 10000    # milliseconds an app has to object, and to save its work


class Inhibitor(Object):
    """An app's wish that something doesn't happen."""
    XML = """<interface name="org.gnome.SessionManager.Inhibitor">
      <method name="GetAppId"><arg type="s" direction="out"/></method>
      <method name="GetClientId"><arg type="o" direction="out"/></method>
      <method name="GetReason"><arg type="s" direction="out"/></method>
      <method name="GetFlags"><arg type="u" direction="out"/></method></interface>"""

    def __init__(self, number, sender, app_id, why, flags):
        super().__init__(f"{PATH}/Inhibitor{number}")
        self.sender, self.app_id, self.why, self.flags = sender, app_id, why, flags
        self.held = None  # logind's file for it
        what = ":".join(word for flag, word in HELD.items() if flags & flag)
        if what:
            inhibit(what, why or "Busy", "block", self._got, known(app_id)[0])

    def _got(self, file):
        if self.numbers:
            self.held = file
        elif file is not None:  # over already
            os.close(file)

    def let_go(self):
        if self.held is not None:
            os.close(self.held)
            self.held = None

    def drop(self):
        super().drop()
        self.let_go()

    def GetAppId(self):
        return self.app_id

    def GetClientId(self):
        return next((c.path for c in manager.clients.values() if c.sender == self.sender), "/")

    def GetReason(self):
        return self.why

    def GetFlags(self):
        return self.flags


class Client(Object):
    """A program that wants to know when the session ends."""
    XML = """<interface name="org.gnome.SessionManager.ClientPrivate">
      <method name="EndSessionResponse"><arg type="b" direction="in"/><arg type="s" direction="in"/>
      </method>
      <signal name="Stop"/><signal name="QueryEndSession"><arg type="u"/></signal>
      <signal name="EndSession"><arg type="u"/></signal><signal name="CancelEndSession"/>
    </interface>"""

    def __init__(self, number, sender, app_id):
        super().__init__(f"{PATH}/Client{number}")
        self.sender, self.app_id = sender, app_id
        self.objects = None  # why the session shouldn't end, "" for no particular reason

    def EndSessionResponse(self, fine, why, sender):
        if sender != self.sender:
            raise Refused("That isn't you")
        self.objects = None if fine else why
        manager.answered(self)


class Manager(Object):
    XML = """<interface name="org.gnome.SessionManager">
      <method name="RegisterClient"><arg type="s" direction="in"/><arg type="s" direction="in"/>
        <arg type="o" direction="out"/></method>
      <method name="UnregisterClient"><arg type="o" direction="in"/></method>
      <method name="Inhibit"><arg type="s" direction="in"/><arg type="u" direction="in"/>
        <arg type="s" direction="in"/><arg type="u" direction="in"/>
        <arg type="u" direction="out"/></method>
      <method name="Uninhibit"><arg type="u" direction="in"/></method>
      <method name="IsInhibited"><arg type="u" direction="in"/><arg type="b" direction="out"/>
      </method>
      <method name="GetInhibitors"><arg type="ao" direction="out"/></method>
      <method name="Logout"><arg type="u" direction="in"/></method>
      <method name="Shutdown"/><method name="Reboot"/><method name="Suspend"/>
      <method name="RequestShutdown"/><method name="RequestReboot"/>
      <method name="CanShutdown"><arg type="u" direction="out"/></method>
      <method name="CanReboot"><arg type="u" direction="out"/></method>
      <method name="CanSuspend"><arg type="u" direction="out"/></method>
      <method name="CanRebootToFirmwareSetup"><arg type="b" direction="out"/></method>
      <method name="SetRebootToFirmwareSetup"><arg type="b" direction="in"/></method>
      <method name="IsSessionRunning"><arg type="b" direction="out"/></method>
      <signal name="ClientAdded"><arg type="o"/></signal>
      <signal name="ClientRemoved"><arg type="o"/></signal>
      <signal name="InhibitorAdded"><arg type="o"/></signal>
      <signal name="InhibitorRemoved"><arg type="o"/></signal>
      <signal name="SessionRunning"/><signal name="SessionOver"/>
      <property name="SessionName" type="s" access="read"/>
      <property name="Renderer" type="s" access="read"/>
      <property name="SessionIsActive" type="b" access="read"/>
      <property name="InhibitedActions" type="u" access="read"/>
      <property name="RestoreSupported" type="b" access="read"/>
    </interface>"""
    SessionName, Renderer, SessionIsActive, RestoreSupported = "atrium", "", True, False

    def __init__(self):
        super().__init__(PATH)
        self.count = 0
        self.clients, self.inhibitors = {}, {}  # by path, by number
        self.asked = set()      # clients that haven't answered yet
        self.then = None        # what happens when all have
        self.timer = 0
        self.ending = False
        hear(SESSION, "org.freedesktop.DBus", "org.freedesktop.DBus", "NameOwnerChanged",
             lambda _path, values: values[2] or self._left(values[0]))

    # --- clients ---

    def RegisterClient(self, app_id, _startup_id, sender):
        if any(client.sender == sender for client in self.clients.values()):
            raise Refused("Already registered", NAME + ".AlreadyRegistered")
        self.count += 1
        client = Client(self.count, sender, app_id)
        self.clients[client.path] = client
        self.tell("ClientAdded", "(o)", client.path)
        return client.path

    def UnregisterClient(self, path):
        client = self.clients.pop(path, None)
        if client is None:
            raise Refused("No such client", NAME + ".NotRegistered")
        client.drop()
        self.tell("ClientRemoved", "(o)", path)
        self.answered(client)

    def _left(self, sender):
        """A program has ended; what it wanted ends with it."""
        for path in [p for p, client in self.clients.items() if client.sender == sender]:
            self.UnregisterClient(path)
        for cookie in [c for c, one in self.inhibitors.items() if one.sender == sender]:
            self.Uninhibit(cookie)

    # --- what apps hold up ---

    def Inhibit(self, app_id, _window, why, flags, sender):
        if not flags & (LOGOUT | SWITCH | SUSPEND | IDLE | AUTOMOUNT):
            raise Refused("Inhibit what?", NAME + ".GeneralError")
        self.count += 1
        self.inhibitors[self.count] = one = Inhibitor(self.count, sender, app_id, why, flags)
        self._inhibited("InhibitorAdded", one)
        return self.count

    def Uninhibit(self, cookie):
        one = self.inhibitors.pop(cookie, None)
        if one is None:
            raise Refused("No such cookie", NAME + ".GeneralError")
        one.drop()
        self._inhibited("InhibitorRemoved", one)

    def _inhibited(self, signal, one):
        self.tell(signal, "(o)", one.path)
        self.tell_changed(InhibitedActions=GLib.Variant("u", self.InhibitedActions()))

    def InhibitedActions(self):
        flags = 0
        for one in self.inhibitors.values():
            flags |= one.flags
        return flags

    def IsInhibited(self, flags):
        return bool(self.InhibitedActions() & flags)

    def GetInhibitors(self):
        return [one.path for one in self.inhibitors.values()]

    # --- the end ---

    def ask(self, signal, wait, then):
        """Tells every client, waits for their answers but not for ever, then goes on."""
        if self.timer:  # somebody else asked just now
            GLib.source_remove(self.timer)
            self._enough()
        self.asked, self.then = set(self.clients.values()), then
        for client in self.asked:
            client.objects = None
            client.tell(signal, "(u)", 0, to=client.sender)
        self.timer = GLib.timeout_add(wait if self.asked else 0, self._enough)

    def answered(self, client):
        self.asked.discard(client)
        if self.timer and not self.asked:
            GLib.source_remove(self.timer)
            self._enough()

    def _enough(self):
        self.timer = 0
        for client in self.asked:
            if installed(client.app_id):  # and not some helper
                client.objects = "Not responding"
        self.asked = set()
        self.then()
        return False

    def objections(self):
        """[(who, their icon, why)]: apps that are busy or have unsaved work."""
        found = [(one.app_id, one.why) for one in self.inhibitors.values() if one.flags & LOGOUT]
        said = {one.sender for one in self.inhibitors.values() if one.flags & LOGOUT}
        found += [(client.app_id, client.objects) for client in self.clients.values()
                  if client.objects is not None and client.sender not in said]
        return list(dict.fromkeys((*known(app_id), why) for app_id, why in found))

    def end(self, what):
        """The apps save their work; then it happens."""
        if not self.ending:
            self.ending = True
            for finish in last:
                try:
                    finish()
                except Exception:  # noqa: BLE001 - it ends all the same
                    traceback.print_exc()
            self.ask("EndSession", SAVE, lambda: self._leave(what))

    def _leave(self, what):
        def answered(_values, error):
            if error:
                self.cancel()
                notify(f"Couldn't {'restart' if what == 'restart' else 'shut down'}",
                       reason(error), "dialog-warning-symbolic")
        self.ending = False
        if what == "logout":
            self.tell("SessionOver")
            for client in self.clients.values():
                client.tell("Stop", to=client.sender)
            subprocess.Popen(["pkill", "-TERM", "-x", "zen-desktop"])
            return
        for one in self.inhibitors.values():  # you were told, and said yes
            one.let_go()
        call(SYSTEM, *LOGIND, ENDS[what], GLib.Variant("(b)", (True,)), answered)

    def cancel(self):
        """Nothing ends after all."""
        if self.timer:
            GLib.source_remove(self.timer)
            self.timer = 0
        self.ending = False
        for client in self.clients.values():
            client.objects = None
            client.tell("CancelEndSession", to=client.sender)

    @staticmethod
    def _allowed():
        if forbidden("log-out"):
            raise Refused("Logging out has been switched off", NAME + ".LockedDown")

    def Logout(self, mode):
        """mode 0: asks; 1: only if an app objects; 2: ends at once"""
        self._allowed()
        if mode == 2:
            self.end("logout")
        elif mode == 1:
            self.ask("QueryEndSession", WAIT, lambda: session.box("logout") if self.objections()
                     else self.end("logout"))
        else:
            session.box("logout")

    def Shutdown(self):
        self._allowed()
        session.box("poweroff")

    def Reboot(self):
        self._allowed()
        session.box("restart")

    def RequestShutdown(self):
        self._allowed()
        self.end("poweroff")

    def RequestReboot(self):
        self._allowed()
        self.end("restart")

    def _login(self, method, args=None, answer=lambda values: None):
        """Passes it on to logind, and its answer back."""
        interface = self.interfaces[0].name
        invocation, name = self.invocation, self.invocation.get_method_name()

        def answered(values, error):
            if error:
                invocation.return_dbus_error(NAME + ".GeneralError", reason(error))
            else:
                invocation.return_value(self.pack(interface, name, answer(values)))
        call(SYSTEM, *LOGIND, method, args, answered)
        return self.LATER

    def Suspend(self):
        return self._login("Suspend", GLib.Variant("(b)", (True,)))

    def CanShutdown(self):
        return 0 if forbidden("log-out") else self._login(
            "CanPowerOff", answer=lambda values: CAN.get(values[0], 0))

    def CanReboot(self):
        return 0 if forbidden("log-out") else self._login(
            "CanReboot", answer=lambda values: CAN.get(values[0], 0))

    def CanSuspend(self):
        return self._login("CanSuspend", answer=lambda values: CAN.get(values[0], 0))

    def CanRebootToFirmwareSetup(self):
        return self._login("CanRebootToFirmwareSetup", answer=lambda values: values[0] == "yes")

    def SetRebootToFirmwareSetup(self, on):
        return self._login("SetRebootToFirmwareSetup", GLib.Variant("(b)", (on,)))

    def IsSessionRunning(self):
        return True


class Session(Object):
    """For Atrium's own box."""
    XML = """<interface name="dev.atrium.Session">
      <method name="QueryEnd"><arg type="s" direction="in"/><arg type="a(sss)" direction="out"/>
      </method>
      <method name="Objections"><arg type="s" direction="in"/><arg type="a(sss)" direction="out"/>
      </method>
      <method name="End"><arg type="s" direction="in"/></method>
      <method name="CancelEnd"/></interface>"""

    def __init__(self):
        super().__init__("/dev/atrium/Session")

    def QueryEnd(self, what):
        """Asks the apps whether the session may end; who objects: name, icon, why."""
        if manager.ending:
            raise Refused("It ends already")
        invocation = self.invocation
        manager.ask("QueryEndSession", WAIT, lambda: self._tell(what, invocation))
        return self.LATER

    def Objections(self, what):
        """The same without asking them again."""
        self._tell(what, self.invocation)
        return self.LATER

    @staticmethod
    def _tell(what, invocation):
        def answer(values, _error=None):
            """Who only told logind doesn't mind that you log out."""
            others = [(who, "", why) for held, who, why, mode, _uid, pid in values[0]
                      if mode == "block" and "shutdown" in held.split(":")
                      and pid != os.getpid()] if values else []
            invocation.return_value(GLib.Variant("(a(sss))", (manager.objections() + others,)))
        if what == "logout":
            answer(None)
        else:
            call(SYSTEM, *LOGIND, "ListInhibitors", done=answer)

    def End(self, what):
        manager.end(what)

    def CancelEnd(self):
        manager.cancel()

    @staticmethod
    def box(what):
        """Has the desktop service ask you."""
        call(SESSION, "dev.atrium.Shell", "/dev/atrium/Shell", "org.gtk.Actions", "Activate",
             GLib.Variant("(sava{sv})", ("end", [GLib.Variant("s", what)], {})),
             flags=Gio.DBusCallFlags.NO_AUTO_START)


manager = session = None


def there():
    """The portal of GTK's apps ("keep awake", "unsaved work") looks for the session manager when it
    starts. One that has started before us, at login, does so again."""
    subprocess.Popen(["systemctl", "--user", "try-restart", "xdg-desktop-portal-gtk.service"],
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def start(quit_):
    global manager, session
    manager, session = Manager(), Session()
    own(NAME, there, quit_)
    own("dev.atrium.Session")

    def active(there_):
        manager.SessionIsActive = there_.get("Active", manager.SessionIsActive)
        manager.tell_changed(SessionIsActive=GLib.Variant("b", manager.SessionIsActive))

    def found(values, _error):
        if values:
            mine = SYSTEM, LOGIND[0], values[0], LOGIND[0] + ".Session"
            properties(*mine, active)
            changes(*mine, lambda changed: "Active" in changed and active(changed))
    call(SYSTEM, *LOGIND, "GetSession", GLib.Variant("(s)", ("auto",)), found)
