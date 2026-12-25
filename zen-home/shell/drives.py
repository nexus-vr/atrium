"""USB sticks, cards, discs and phones: mounted when plugged in (if GNOME's setting says so), with
a notification that opens or ejects them; and the boxes that takes: a passphrase, "still in use".
Files and GTK's other apps have theirs shown here, too (org.gtk.MountOperationHandler)."""
import os

from ask import Ask, Field
from bus import Object, own
from common import (LOCKED, SESSION, Gio, GLib, Gtk, Notice, Panel, app_row, call, fill, known,
                    notify, open_app, settings, windows)

HANDLED, ABORTED = Gio.MountOperationResult.HANDLED, Gio.MountOperationResult.ABORTED
UNHANDLED = Gio.MountOperationResult.UNHANDLED
ICON, EJECT = "drive-removable-media-symbolic", "media-eject-symbolic"
AUTOMOUNT = 16  # what an app may hold up (session/manager.py)
# What cryptsetup, UDisks and libblockdev say to a wrong passphrase; it has no code of its own.
WRONG = ("No key available", "Incorrect passphrase",
         "Failed to load device's parameters: Invalid argument",
         "Failed to load device's parameters: Operation not permitted")


def program(pid):
    """The app a process belongs to, by the windows it or its parents have: its name and icon."""
    apps = {window["pid"]: window["app_id"] for window in windows() if window.get("app_id")}
    at = pid
    try:
        while at > 1:
            if at in apps:
                return known(apps[at])
            with open(f"/proc/{at}/stat") as file:
                at = int(file.read().rsplit(")", 1)[1].split()[1])
        with open(f"/proc/{pid}/comm") as file:
            return file.read().strip(), ""
    except OSError:  # it has ended
        return None


class Passphrase(Ask):
    """answer(text, whether to remember it), or answer(None, False) if it is cancelled."""

    def __init__(self, app, message, flags, answer):
        title, _, text = message.partition("\n")
        super().__init__(app, title, text, [Field("password", "")], "Unlock")
        self.to(answer)
        self.setting = settings("org.gnome.shell")
        self.tick.set_label("Remember the password")
        self.tick.set_active(self.setting.get_boolean("remember-mount-password"))
        self.tick.set_visible(bool(flags & Gio.AskPasswordFlags.SAVING_SUPPORTED))
        self.present()

    def to(self, answer):
        """Who gets the answer now."""
        def typed(texts):
            remember = self.tick.get_visible() and self.tick.get_active()
            self.setting.set_boolean("remember-mount-password", remember)
            answer(texts["password"], remember)
        self.done, self.on_cancel = typed, lambda: answer(None, False)


class Choice(Panel):
    """A question with its answers, and the programs it is about: answer(number), or answer(-1) if
    it is closed."""

    def __init__(self, app, message, choices, answer, pids=()):
        super().__init__(app, message.partition("\n")[0], 420, cancel=lambda: answer(-1))
        self.answer = answer
        self.title = self.label("", "panel-title")
        self.text = self.label("")
        self.programs = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=8, visible=False)
        self.box.append(self.programs)
        last, *_ = self.buttons(*((choice, "", lambda number=number: self._picked(number))
                                  for number, choice in reversed(list(enumerate(choices)))))
        self.show(message, pids)
        last.grab_focus()  # "Cancel"
        self.present()

    def show(self, message, pids):
        title, _, text = message.partition("\n")
        self.title.set_label(title)
        self.text.set_label(text)
        self.text.set_visible(bool(text))
        fill(self.programs, [app_row(*one) for one in dict.fromkeys(map(program, pids)) if one])

    def _picked(self, number):
        self.finish()
        self.answer(number)

    def finish(self):
        self.on_cancel = None
        self.close()


class Handler(Object):
    """The boxes of other programs, each has one at a time. GTK closes a box when it has its
    answer, so a wrong passphrase is the program's to tell."""
    XML = """<interface name="org.Gtk.MountOperationHandler">
      <method name="AskPassword"><arg type="s" direction="in"/><arg type="s" direction="in"/>
        <arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="s" direction="in"/>
        <arg type="u" direction="in"/>
        <arg type="u" direction="out"/><arg type="a{sv}" direction="out"/></method>
      <method name="AskQuestion"><arg type="s" direction="in"/><arg type="s" direction="in"/>
        <arg type="s" direction="in"/><arg type="as" direction="in"/>
        <arg type="u" direction="out"/><arg type="a{sv}" direction="out"/></method>
      <method name="ShowProcesses"><arg type="s" direction="in"/><arg type="s" direction="in"/>
        <arg type="s" direction="in"/><arg type="ai" direction="in"/><arg type="as" direction="in"/>
        <arg type="u" direction="out"/><arg type="a{sv}" direction="out"/></method>
      <method name="Close"/></interface>"""

    def __init__(self, app):
        super().__init__("/org/gtk/MountOperationHandler")
        self.app = app
        self.open = {}  # who asked -> (number, box, the call that waits for its answer)
        own("org.gtk.MountOperationHandler")

    def _answer(self, sender, result, **details):
        _number, _box, waits = self.open.pop(sender)
        waits.return_value(GLib.Variant("(ua{sv})", (result, details)))

    def AskPassword(self, number, message, _icon, _user, _domain, flags, sender):
        def answer(password, remember):
            if password is None:
                self._answer(sender, ABORTED)
                return
            box.finish()
            self._answer(sender, HANDLED, password=GLib.Variant("s", password),
                         password_save=GLib.Variant("u", _save(remember)))
        self.Close(sender)
        box = Passphrase(self.app, message, flags, answer)
        self.open[sender] = number, box, self.invocation
        return self.LATER

    def AskQuestion(self, number, message, _icon, choices, sender):
        return self.ShowProcesses(number, message, _icon, (), choices, sender)

    def ShowProcesses(self, number, message, _icon, pids, choices, sender):
        def answer(choice):
            if choice < 0:
                self._answer(sender, ABORTED)
            else:
                self._answer(sender, HANDLED, choice=GLib.Variant("i", choice))
        waits = self.invocation
        if sender in self.open and self.open[sender][0] == number:  # other programs now
            box = self.open[sender][1]
            box.show(message, pids)
            self._answer(sender, UNHANDLED)
        else:
            self.Close(sender)
            box = Choice(self.app, message, choices, answer, pids)
        self.open[sender] = number, box, waits
        return self.LATER

    def Close(self, sender):
        if sender in self.open:
            self.open[sender][1].finish()
            self._answer(sender, UNHANDLED)


def _save(remember):
    return Gio.PasswordSave.PERMANENTLY if remember else Gio.PasswordSave.NEVER


class Drives:
    def __init__(self, app):
        self.app = app
        self.quiet = set()  # mounted without a word: they were there before you
        self.ready = {}  # where it is mounted -> the notice about it
        self.settings = Gio.Settings.new("org.gnome.desktop.media-handling")
        self.monitor = Gio.VolumeMonitor.get()
        self.monitor.connect("volume-added", self._added)
        self.monitor.connect("mount-added", self._mounted)
        self.monitor.connect("mount-removed", self._gone)
        Handler(app)
        GLib.idle_add(self.all_there)
        self.lock = Gio.File.new_for_path(LOCKED).monitor_file(Gio.FileMonitorFlags.NONE, None)
        self.lock.connect("changed", lambda *_: os.path.exists(LOCKED) or self.all_there())

    # --- mounting ----------------------------------------------------------------------------

    def all_there(self):
        """At login and after the lock: what was plugged in before is mounted too, but asks
        nothing."""
        for volume in self.monitor.get_volumes():
            if self._wanted(volume):
                self.quiet.add(volume.get_name())
                volume.mount(Gio.MountMountFlags.NONE, None, None, self._tried)

    def _wanted(self, volume):
        return (self.settings.get_boolean("automount") and volume.should_automount()
                and volume.can_mount() and volume.get_mount() is None
                and not os.path.exists(LOCKED))

    @staticmethod
    def _tried(volume, result):
        try:
            volume.mount_finish(result)
        except GLib.Error:  # it needs a passphrase: Files asks for it
            pass

    def _added(self, _monitor, volume):
        self.quiet.discard(volume.get_name())
        call(SESSION, "org.gnome.SessionManager", "/org/gnome/SessionManager",
             "org.gnome.SessionManager", "IsInhibited", GLib.Variant("(u)", (AUTOMOUNT,)),
             lambda held, _error: (held and held[0]) or self._wanted(volume)
             and self.mount(volume), flags=Gio.DBusCallFlags.NO_AUTO_START)

    def mount(self, volume, box=None):
        """Asks for the passphrase if it has one, and once more in the same box if it was wrong."""
        operation = Gio.MountOperation()

        def answer(password, remember):
            if password is None:
                operation.reply(ABORTED)
                return
            operation.set_password(password)
            operation.set_password_save(_save(remember))
            operation.reply(HANDLED)

        def asked(_operation, message, _user, _domain, flags):
            nonlocal box
            operation.stop_emission_by_name("ask-password")
            if box:
                box.to(answer)
                box.wrong("Wrong passphrase. Try again.")
            else:
                box = Passphrase(self.app, message, flags, answer)

        def mounted(_volume, result):
            try:
                volume.mount_finish(result)
            except GLib.Error as error:
                if box and not box.on_cancel:  # you closed it
                    return
                if box and any(text in error.message for text in WRONG):
                    self.mount(volume, box)
                    return
                notify(f"Couldn't open {volume.get_name()}", error.message, ICON)
            if box:
                box.finish()
        operation.connect("ask-password", asked)
        volume.connect("removed", lambda *_: box and box.finish())
        volume.mount(Gio.MountMountFlags.NONE, operation, None, mounted)

    def _mounted(self, _monitor, mount):
        """It is there now. What to do with a disc or a camera's card is in Settings > Apps."""
        volume = mount.get_volume()
        if mount.is_shadowed() or volume is None:  # a folder someone mounted, not a drive
            return
        if volume.get_name() in self.quiet or not (mount.can_eject() or mount.can_unmount()):
            return

        def guessed(_mount, result):
            try:
                kinds = mount.guess_content_type_finish(result)
            except GLib.Error:
                kinds = []
            if kinds:
                self._autorun(mount, kinds)
            else:
                call(SESSION, "org.gnome.Shell.HotplugSniffer", "/org/gnome/Shell/HotplugSniffer",
                     "org.gnome.Shell.HotplugSniffer", "SniffURI",
                     GLib.Variant("(s)", (mount.get_root().get_uri(),)),
                     lambda found, _error: self._autorun(mount, found[0] if found else []))
        if self.settings.get_boolean("autorun-never"):
            self._ready(mount)
        else:
            mount.guess_content_type(False, None, guessed)

    def _autorun(self, mount, kinds):
        kinds = [kind for kind in kinds if kind != "x-content/win32-software"]
        apps = {}  # its .desktop name -> what it is called
        for kind in kinds:
            app = Gio.AppInfo.get_default_for_type(kind, False)
            if app:
                apps[app.get_id()] = app.get_display_name()
        first, uri = kinds[0] if kinds else None, mount.get_root().get_uri()
        if first in self.settings.get_strv("autorun-x-content-ignore"):
            return
        if first in self.settings.get_strv("autorun-x-content-open-folder"):
            open_app(uri)
        elif first in self.settings.get_strv("autorun-x-content-start-app") and apps:
            open_app(next(iter(apps)), uri)
        else:
            self._ready(mount, apps)

    def _ready(self, mount, apps=None):
        def picked(action):
            if action == "eject":
                self.eject(mount)
            elif action == "default":
                open_app(mount.get_root().get_uri())
            else:
                open_app(action, mount.get_root().get_uri())
        self.ready[mount.get_root().get_uri()] = notify(
            mount.get_name(), "Connected and ready to use.", ICON,
            (*((app, f"Open with {name}") for app, name in (apps or {}).items()),
             ("default", "Open"), ("eject", "Eject")), picked)

    def _gone(self, _monitor, mount):
        """Unplugged or ejected: nothing to open any more."""
        notice = self.ready.pop(mount.get_root().get_uri(), None)
        if notice:
            notice.close()

    # --- ejecting ----------------------------------------------------------------------------

    def eject(self, mount):
        """Puts the whole drive away if it can be, so it can be unplugged."""
        name, drive = mount.get_name(), mount.get_drive()
        operation, box, notice = Gio.MountOperation(), None, None

        def answer(choice):
            if choice < 0:
                operation.reply(ABORTED)
            else:
                operation.set_choice(choice)
                operation.reply(HANDLED)

        def busy(_operation, message, pids, choices):
            nonlocal box
            operation.stop_emission_by_name("show-processes")
            if box and box.on_cancel:
                box.show(message, pids)
            else:
                box = Choice(self.app, message.replace("Volume", name, 1), choices, answer, pids)

        def writing(_operation, message, _time, left):
            nonlocal notice
            if left:
                title, _, text = message.partition("\n")
                notice = Notice(title, text, EJECT, instead=notice)

        def done(source, result, finish, text):
            if box:
                box.finish()
            try:
                getattr(source, finish)(result)
                Notice(text, "", EJECT, instead=notice)
            except GLib.Error as error:
                if notice:
                    notice.close()
                if not error.matches(Gio.io_error_quark(), Gio.IOErrorEnum.FAILED_HANDLED):
                    notify(f"Couldn't eject {name}", error.message, EJECT)
        operation.connect("show-processes", busy)
        operation.connect("show-unmount-progress", writing)
        how = Gio.MountUnmountFlags.NONE, operation, None, done
        if mount.can_eject():
            mount.eject_with_operation(*how, "eject_with_operation_finish",
                                       f"{name} can be unplugged")
        elif drive and drive.can_stop():
            drive.stop(*how, "stop_finish", f"{name} can be unplugged")
        else:
            mount.unmount_with_operation(*how, "unmount_with_operation_finish",
                                         f"{name} has been unmounted")

    def eject_all(self):
        """The keyboard's eject key."""
        found = [m for m in self.monitor.get_mounts() if m.get_volume() and m.can_eject()]
        for mount in found:
            self.eject(mount)
        if not found:
            notify("Nothing to eject")
