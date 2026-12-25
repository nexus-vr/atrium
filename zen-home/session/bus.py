"""What Atrium's services share, without a window: D-Bus calls that don't hold up the caller,
logind's locks, objects of our own; GNOME's settings; notifications; and lines for Zen."""
import inspect
import os

from gi.repository import Gio, GLib

SYSTEM, SESSION = Gio.BusType.SYSTEM, Gio.BusType.SESSION
RUNTIME = os.environ.get("XDG_RUNTIME_DIR", f"/run/user/{os.getuid()}")
LOCKED = os.path.join(RUNTIME, "zen-locked")  # there while the screen is locked
LOGIND = ("org.freedesktop.login1", "/org/freedesktop/login1", "org.freedesktop.login1.Manager")
PROPERTIES = "org.freedesktop.DBus.Properties"
FAILED = "org.freedesktop.DBus.Error.Failed"
last = []  # functions: what a part still has to do before the session ends (manager.py calls them)


def control(line):
    """A line for Zen (window-list.h)."""
    try:
        fd = os.open(os.path.join(RUNTIME, "zen-control"), os.O_WRONLY | os.O_NONBLOCK)
    except OSError:
        return False
    try:
        os.write(fd, (line + "\n").encode())
    except OSError:
        return False
    finally:
        os.close(fd)
    return True


def settings(schema, heard=None):
    """GNOME's settings of that name, or None if they aren't installed; heard(key) at a change."""
    source = Gio.SettingsSchemaSource.get_default()
    if not source or not source.lookup(schema, True):
        return None
    there = Gio.Settings.new(schema)
    if heard:
        there.connect("changed", lambda _settings, key: heard(key))
    return there


def forbidden(what):
    """Has whoever looks after this PC forbidden it (org.gnome.desktop.lockdown)?"""
    there = settings("org.gnome.desktop.lockdown")
    return bool(there and there.get_boolean("disable-" + what))


def installed(app_id):
    """The app with that .desktop name (or path, or without the ending), or None."""
    try:
        return Gio.DesktopAppInfo.new(os.path.basename(app_id).removesuffix(".desktop")
                                      + ".desktop")
    except TypeError:
        return None


def known(app_id):
    """What the app calls itself, and its icon."""
    info = installed(app_id)
    if info is None:
        return os.path.basename(app_id) or "An app", ""
    icon = info.get_icon()
    return info.get_display_name(), icon.to_string() if icon else ""


def call(bus, name, path, interface, method, args=None, done=None, timeout=25000,
         flags=Gio.DBusCallFlags.NONE):
    """Calls a method and goes on at once; then done(values, error): its answer, or None and why."""
    def answered(connection, result):
        try:
            values, error = connection.call_finish(result).unpack(), None
        except GLib.Error as problem:
            values, error = None, problem
        if done:
            done(values, error)
    try:
        Gio.bus_get_sync(bus).call(name, path, interface, method, args, None, flags, timeout, None,
                                   answered)
    except GLib.Error as error:  # no such bus
        if done:
            done(None, error)


def session_service(method, done=None, *args):
    """Asks our own session service (manager.py): "QueryEnd", "End" ..."""
    call(SESSION, "dev.atrium.Session", "/dev/atrium/Session", "dev.atrium.Session", method,
         GLib.Variant("(" + "s" * len(args) + ")", args), done, 3000,
         Gio.DBusCallFlags.NO_AUTO_START)


def reason(error):
    """What went wrong, without D-Bus's own words in front."""
    return error.message.split(": ", 1)[-1] if Gio.dbus_error_is_remote_error(error) \
        else error.message


def properties(bus, name, path, interface, done):
    """done(all the interface's properties); an empty dictionary if nobody answers."""
    call(bus, name, path, PROPERTIES, "GetAll", GLib.Variant("(s)", (interface,)),
         lambda values, _error: done(values[0] if values else {}))


def write(bus, name, path, interface, key, value, done=None):
    """Sets a property; `value` is a GLib.Variant."""
    call(bus, name, path, PROPERTIES, "Set", GLib.Variant("(ssv)", (interface, key, value)), done)


def hear(bus, name, interface, signal, heard, path=None, argument=None):
    """heard(path, values) at each such signal; returns the function that ends it."""
    try:
        connection = Gio.bus_get_sync(bus)
    except GLib.Error:
        return lambda: None
    number = connection.signal_subscribe(
        name, interface, signal, path, argument, Gio.DBusSignalFlags.NONE,
        lambda _bus, _sender, where, _interface, _signal, values: heard(where, values.unpack()))
    return lambda: connection.signal_unsubscribe(number)


def changes(bus, name, path, interface, heard):
    """heard(properties that changed) at each change; returns the function that ends it."""
    return hear(bus, name, PROPERTIES, "PropertiesChanged",
                lambda _path, values: heard(values[1]), path, interface)


def watch(bus, name, there, gone=None):
    """there() when a program owns the name, now or later; gone() when it doesn't."""
    return Gio.bus_watch_name(bus, name, Gio.BusNameWatcherFlags.NONE, lambda *_: there(),
                              lambda *_: gone and gone())


def inhibit(what, why, mode, done, who="Atrium"):
    """logind's lock on `what` ("sleep", "handle-power-key" ...): done(fd), or None. It holds
    until the fd is closed, or this program ends."""
    def answered(connection, result):
        try:
            answer, files = connection.call_with_unix_fd_list_finish(result)
            done(files.get(answer.unpack()[0]))
        except GLib.Error:
            done(None)
    try:
        Gio.bus_get_sync(SYSTEM).call_with_unix_fd_list(
            *LOGIND, "Inhibit", GLib.Variant("(ssss)", (what, who, why, mode)), None,
            Gio.DBusCallFlags.NONE, 5000, None, None, answered)
    except GLib.Error:
        done(None)


def sleep(how="Suspend"):
    """Suspend or Hibernate; a PC that can't hibernate is suspended."""
    def asked(_answer, error):
        if error:
            notify(f"Couldn't {how.lower()}", reason(error), "dialog-warning-symbolic")

    def can(answer, error):
        if error or answer[0] in ("no", "na"):
            if how != "Suspend":
                sleep()
            else:
                notify("This computer can't suspend", "", "dialog-warning-symbolic")
        else:
            call(SYSTEM, *LOGIND, how, GLib.Variant("(b)", (True,)), asked)
    call(SYSTEM, *LOGIND, "Can" + how, done=can)


NOTES = ("org.freedesktop.Notifications", "/org/freedesktop/Notifications",
         "org.freedesktop.Notifications")
NOBODY = "org.freedesktop.DBus.Error.ServiceUnknown", "org.freedesktop.DBus.Error.NameHasNoOwner"


class Notice:
    """A desktop notification; on_action(name) when one of its actions, or itself ("default"), is
    picked, on_away() when you take it away. `instead`: an older one whose place it takes. At login
    it waits for the bar."""
    picked = {}  # number -> (on_action, on_away), of all that are still there
    listening = False

    def __init__(self, title, body="", icon="", actions=(), on_action=None, hints=None,
                 app="Atrium", instead=None, on_away=None):
        self.number, self.gone = 0, False
        if on_action and not Notice.listening:
            Notice.listening = True
            hear(SESSION, NOTES[0], NOTES[2], "ActionInvoked", self._heard)
            hear(SESSION, NOTES[0], NOTES[2], "NotificationClosed", self._heard)

        flat = [text for pair in actions for text in pair]

        def send(tries=15):
            call(SESSION, *NOTES, "Notify",
                 GLib.Variant("(susssasa{sv}i)", (app, instead.number if instead else 0, icon,
                                                  title, body, flat, hints or {}, -1)),
                 lambda values, error: shown(values, error, tries),
                 flags=Gio.DBusCallFlags.NO_AUTO_START)  # (or other desktops' programs start)
            return False

        def shown(values, error, tries):
            if not values:
                if tries and not self.gone and Gio.DBusError.get_remote_error(error) in NOBODY:
                    GLib.timeout_add_seconds(2, send, tries - 1)
                return
            self.number = values[0]
            if on_action:
                Notice.picked[self.number] = on_action, on_away
            if self.gone:
                self.close()
        send()

    @staticmethod
    def _heard(_path, values):
        number, what = values
        on_action, on_away = Notice.picked.pop(number, (None, None))
        if on_action and isinstance(what, str):
            on_action(what)
        elif on_away and what == 2:
            on_away()

    def close(self):
        """Takes it back."""
        self.gone = True
        if self.number:
            call(SESSION, *NOTES, "CloseNotification", GLib.Variant("(u)", (self.number,)))


def notify(*args, **more):
    return Notice(*args, **more)


class Refused(Exception):
    """Raised by a method of an Object: the caller gets this error."""

    def __init__(self, message="", name=FAILED):
        super().__init__(message)
        self.name = name


class Object:
    """An object of ours on the session bus. XML describes its interfaces; a call runs the method
    of that name, with `sender` too if it asks for it. A property is an attribute of its name.
    LATER: the method has kept self.invocation and answers by itself."""
    XML = ""
    LATER = object()

    def __init__(self, path, bus=SESSION):
        self.path, self.connection = path, Gio.bus_get_sync(bus)
        self.interfaces = Gio.DBusNodeInfo.new_for_xml(f"<node>{self.XML}</node>").interfaces
        self.numbers = [self.connection.register_object(
            path, interface, self._called, self._read, self._written) for interface in self.interfaces]

    def drop(self):
        for number in self.numbers:
            self.connection.unregister_object(number)
        self.numbers = []

    def _called(self, _bus, sender, _path, interface, method, args, invocation):
        self.invocation = invocation
        function = getattr(self, method)
        more = {"sender": sender} if "sender" in inspect.signature(function).parameters else {}
        try:
            answer = function(*args.unpack(), **more)
        except Refused as error:
            invocation.return_dbus_error(error.name, str(error))
            return
        except Exception as error:  # noqa: BLE001 - the caller gets an answer in any case
            invocation.return_dbus_error(FAILED, repr(error))
            raise
        if answer is not self.LATER:
            invocation.return_value(self.pack(interface, method, answer))

    def pack(self, interface, method, answer=None):
        """The answer of that method as D-Bus wants it."""
        info = next(i for i in self.interfaces if i.name == interface).lookup_method(method)
        kind = "(" + "".join(a.signature for a in info.out_args) + ")"
        if not info.out_args:
            return None
        return GLib.Variant(kind, answer if len(info.out_args) > 1 else (answer,))

    def _read(self, _bus, _sender, _path, interface, name):
        info = next(i for i in self.interfaces if i.name == interface).lookup_property(name)
        value = getattr(self, name)
        return GLib.Variant(info.signature, value() if callable(value) else value)

    def _written(self, _bus, _sender, _path, _interface, name, value):
        getattr(self, "set_" + name)(value.unpack())
        return True

    def tell(self, signal, kind="()", *values, to=None):
        """Sends one of our signals to everybody, or only to that caller."""
        interface = next(i for i in self.interfaces if i.lookup_signal(signal))
        self.connection.emit_signal(to, self.path, interface.name, signal,
                                    GLib.Variant(kind, values))

    def tell_changed(self, **values):
        """Tells everybody that these properties have changed; values are GLib.Variants."""
        interface = next(i for i in self.interfaces if i.lookup_property(next(iter(values))))
        self.connection.emit_signal(None, self.path, PROPERTIES, "PropertiesChanged",
                                    GLib.Variant("(sa{sv}as)", (interface.name, values, [])))


def own(name, taken=None, lost=None):
    """Takes a name on the session bus, also from a program that allows it; so does this one if it
    says what happens then: lost()."""
    flags = Gio.BusNameOwnerFlags
    return Gio.bus_own_name(SESSION, name, flags.REPLACE | flags.ALLOW_REPLACEMENT if lost
                            else flags.REPLACE, None,
                            lambda *_: taken and taken(), lambda *_: lost and lost())
