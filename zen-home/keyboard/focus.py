"""Text boxes of apps that don't tell Zen about them (X11, many Electron
apps): found by the accessibility interface, as screen readers do."""
import gi

gi.require_version("Atspi", "2.0")
from gi.repository import Atspi, GLib  # noqa: E402

MARGIN = 30  # pixels: apps forget the padding around the text


class Focus:
    """Calls back with the kind of the text box that got the keyboard (as in
    zen-text-input.json), or None when something else did."""

    def __init__(self, changed):
        self.changed, self.box, self.kind = changed, None, None
        Atspi.init()
        Atspi.set_timeout(300, 1000)
        self.listener = Atspi.EventListener.new(self._heard)
        self.listener.register("object:state-changed:focused")

    def _heard(self, event):
        try:
            if event.detail1:
                self.box, self.kind = event.source, self._kind(event.source)
            elif event.source == self.box:
                self.box = self.kind = None
            else:
                return
        except GLib.Error:  # the app is busy or gone
            self.box = self.kind = None
            return
        self.changed(self.kind)

    @staticmethod
    def _kind(box):
        role, states = box.get_role(), box.get_state_set()
        if role == Atspi.Role.PASSWORD_TEXT:
            return "password"
        if role == Atspi.Role.TERMINAL:
            return "terminal"
        if states.contains(Atspi.StateType.EDITABLE):
            return "number" if role == Atspi.Role.SPIN_BUTTON else "text"
        return None

    def at(self, pid, x, y):
        """The kind of the text box with the keyboard at that pixel of the
        program's window, or None. GLib.Error if the app doesn't answer."""
        if self.box is None or self.box.get_process_id() != pid:
            return self._pick(pid, x, y)
        place = self.box.get_component_iface().get_extents(Atspi.CoordType.WINDOW)
        return self.kind if (
            place.x - MARGIN < x < place.x + place.width + MARGIN
            and place.y - MARGIN < y < place.y + place.height + MARGIN) else None

    def _pick(self, pid, x, y):
        """The same for one that had the keyboard before we could hear of it."""
        inside, node = self._window(pid), None
        while inside and inside != node:  # as deep as the app goes
            node, part = inside, inside.get_component_iface()
            inside = part and part.get_accessible_at_point(x, y, Atspi.CoordType.WINDOW)
        focused = False  # it, or a part inside it
        while node:
            focused = focused or node.get_state_set().contains(Atspi.StateType.FOCUSED)
            if focused and self._kind(node):
                return self._kind(node)
            node = node.get_parent()
        return None

    @staticmethod
    def _window(pid):
        desktop = Atspi.get_desktop(0)
        for app in map(desktop.get_child_at_index, range(desktop.get_child_count())):
            if app and app.get_process_id() == pid:
                for window in map(app.get_child_at_index, range(app.get_child_count())):
                    if window.get_state_set().contains(Atspi.StateType.ACTIVE):
                        return window
        return None
