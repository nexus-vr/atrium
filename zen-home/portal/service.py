"""D-Bus interfaces in a few lines of Python each, for zen-portal."""
import inspect
import traceback

from gi.repository import Gio, GLib


def _args(signature, direction=""):
    return "".join(f'<arg type="{one}"{direction}/>'
                   for one in GLib.Variant.split_signature(f"({signature})"))


class Interface:
    """METHODS = {name: (in, out)} are answered by functions of the same name:
    they get the arguments and return the answer, a tuple. With an argument
    called `call` they answer later: call.reply(...)."""
    NAME, METHODS, PROPERTIES, SIGNALS = "", {}, {}, {}

    def __init__(self, bus, path):
        self.bus, self.path = bus, path
        xml = "".join(f'<method name="{name}">' + _args(takes, ' direction="in"') +
                      _args(gives, ' direction="out"') + "</method>"
                      for name, (takes, gives) in self.METHODS.items())
        xml += "".join(f'<property name="{name}" type="{kind}" access="read"/>'
                       for name, (kind, _value) in self.PROPERTIES.items())
        xml += "".join(f'<signal name="{name}">{_args(kind)}</signal>'
                       for name, kind in self.SIGNALS.items())
        info = Gio.DBusNodeInfo.new_for_xml(
            f'<node><interface name="{self.NAME}">{xml}</interface></node>')
        self.id = bus.register_object(path, info.interfaces[0], self._called, self._read, None)

    def _called(self, _bus, sender, _path, _interface, method, params, invocation):
        call = Call(invocation, self.METHODS[method][1], sender)
        run = getattr(self, method)
        try:
            if "call" in inspect.signature(run).parameters:
                run(*params.unpack(), call=call)
            else:
                call.reply(*(run(*params.unpack()) or ()))
        except Exception as error:  # noqa: BLE001 - the app gets an answer in any case
            traceback.print_exc()
            invocation.return_dbus_error("org.freedesktop.DBus.Error.Failed", str(error))

    def _read(self, _bus, _sender, _path, _interface, name):
        kind, value = self.PROPERTIES[name]
        return GLib.Variant(kind, value(self) if callable(value) else value)

    def emit(self, signal, *values):
        self.bus.emit_signal(None, self.path, self.NAME, signal,
                             GLib.Variant(f"({self.SIGNALS[signal]})", values))

    def remove(self):
        if self.id:
            self.bus.unregister_object(self.id)
            self.id = 0


class Call:
    def __init__(self, invocation, gives, sender):
        self.invocation, self.gives, self.sender = invocation, gives, sender

    def reply(self, *values, files=None):
        invocation, self.invocation = self.invocation, None
        if invocation:
            invocation.return_value_with_unix_fd_list(
                GLib.Variant(f"({self.gives})", values) if self.gives else None, files)


class Request(Interface):
    """A question on the screen. The app that asked can take it back."""
    NAME = "org.freedesktop.impl.portal.Request"
    METHODS = {"Close": ("", "")}

    def __init__(self, bus, path, closed):
        super().__init__(bus, path)
        self.closed = closed

    def Close(self):
        self.remove()
        self.closed()


class Session(Interface):
    """Something that goes on until the app, or you, end it."""
    NAME = "org.freedesktop.impl.portal.Session"
    METHODS = {"Close": ("", "")}
    PROPERTIES = {"version": ("u", 1)}
    SIGNALS = {"Closed": ""}

    def __init__(self, bus, path, ended=None):
        super().__init__(bus, path)
        self.ended = ended

    def Close(self):
        self.end(tell=False)

    def end(self, tell=True):
        if self.id:
            if tell:
                self.emit("Closed")
            self.remove()
            if self.ended:
                self.ended()
