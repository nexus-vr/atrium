"""Pictures for apps (org.freedesktop.impl.portal.Screenshot): a screenshot,
and the colour of a place you point at."""
import capture
from common import Gio, GLib
from service import Interface, Request


class Screenshot(Interface):
    NAME = "org.freedesktop.impl.portal.Screenshot"
    METHODS = {"Screenshot": ("ossa{sv}", "ua{sv}"), "PickColor": ("ossa{sv}", "ua{sv}")}
    PROPERTIES = {"version": ("u", 2)}

    def __init__(self, bus, path, app):
        super().__init__(bus, path)
        self.app = app

    def _capture(self, handle, call, results):
        """A capture.Capture whose end is the answer to the app."""
        def answer(what):
            request.remove()
            call.reply(*((1, {}) if what is None else (0, results(what))))
        shots = capture.Capture(self.app, answer)
        request = Request(self.bus, handle, lambda: shots.panel and shots.panel.close())
        return shots

    def Screenshot(self, handle, _app_id, _parent, options, call):
        """(xdg-desktop-portal has asked you whether the app may, if the panel
        doesn't come up.)"""
        shots = self._capture(handle, call, lambda path: {
            "uri": GLib.Variant("s", Gio.File.new_for_path(path).get_uri())})
        if options.get("interactive"):
            shots.show(films=False)
        else:
            shots.view()

    def PickColor(self, handle, _app_id, _parent, _options, call):
        self._capture(handle, call, lambda color: {"color": GLib.Variant("(ddd)", color)}).color()
