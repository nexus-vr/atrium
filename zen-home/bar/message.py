"""A line under the bar: what an AI does while it does it, or which app is
starting. (On the bar it would push other things away; above it Atrium and the
menus have their place.)"""
import json
import os
import time

from gi.repository import GLib, Gtk

import apps

ACTIVITY = os.path.join(apps.RUNTIME, "zen-agent-activity.json")    # by zen-agent
STARTED = os.path.join(apps.RUNTIME, "zen-launching.json")          # by zen-open and the launcher
WORKING = os.path.join(apps.RUNTIME, "zen-hermes.busy")
PANEL = os.path.join(apps.RUNTIME, "zen-hermes.state")
WINDOWS = os.path.join(apps.RUNTIME, "zen-windows.json")
SHOWN, STARTING = 2.5, 10       # seconds

# (a popover is at least two radiuses wide)
CSS = """
popover.message > contents { border-radius: 22px; padding: 5px; }
.message label { color: #fafafa; font-size: 14px; font-weight: 500; margin: 5px 12px; }
.message spinner { color: #a3a3a3; min-width: 14px; min-height: 14px; margin-left: 12px; }
.message spinner + label { margin-left: 0; }
.message button { background: transparent; border: 1px solid var(--line-round); border-radius: 9999px;
  box-shadow: none; min-height: 32px; padding: 0; }
.message button:hover { background-color: var(--fill-hover); }
"""


def _read(path):
    try:
        with open(path) as file:
            return json.load(file)
    except (OSError, ValueError):
        return {}


def _activity():
    """What zen-agent does right now."""
    now = _read(ACTIVITY)
    if time.time() - now.get("ts", 0) >= SHOWN:
        return ""
    return "✦  " + (f"{now['by']}: " if now.get("by") else "") + now.get("text", "")


def _hidden_work():
    """Atrium works while its panel is closed."""
    try:
        with open(PANEL) as file:
            closed = file.read().strip() == "hidden"
    except OSError:
        closed = True
    return closed and os.path.exists(WORKING)


def _starting():
    """An app was started and its window isn't there yet."""
    started = _read(STARTED)
    if time.time() - started.get("ts", 0) >= STARTING:
        return ""
    there = {w["id"] for w in _read(WINDOWS) or () if w.get("kind", "app") == "app"}
    return "" if there - set(started.get("windows") or []) else \
        f"Opening {started.get('name') or 'app'}…"


class Message(Gtk.Popover):
    def __init__(self, bar, parent, stop):
        """bar: its window. stop(): ends what Atrium does."""
        super().__init__(autohide=False, has_arrow=False, position=Gtk.PositionType.BOTTOM)
        self.bar = bar
        self.add_css_class("message")
        self.set_parent(parent)
        self.set_offset(0, 16)
        box = Gtk.Box(spacing=6)
        self.spinner = Gtk.Spinner()
        self.text = Gtk.Label(ellipsize=3, max_width_chars=64)
        self.stop = Gtk.Button(label="■  Stop", tooltip_text="Stop what Atrium is doing")
        self.stop.connect("clicked", lambda *_: (stop(), self.popdown()))
        for widget in (self.spinner, self.text, self.stop):
            box.append(widget)
        self.set_child(box)
        GLib.timeout_add(250, self._look)

    def _look(self):
        text, working = _activity(), _hidden_work()
        starting = "" if text or working else _starting()
        text = text or ("✦  Atrium is working" if working else starting)
        self.stop.set_visible(working)
        self.spinner.set_visible(bool(starting))
        self.spinner.set_spinning(bool(starting))
        # Never while the bar has the keyboard: Zen closes a window's popups when
        # it loses that, and ends a program that draws in one just then.
        used = self.bar.is_active() and not self.stop.get_state_flags() & Gtk.StateFlags.ACTIVE
        if not text or used:
            self.popdown()
        elif text != self.text.get_label() or not self.get_visible():
            self.text.set_label(text)
            self.popup()
        return GLib.SOURCE_CONTINUE
