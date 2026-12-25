"""The Zen agent API: what an AI needs to see and drive the Zen desktop fast.

One process (zen-agentd) keeps the accessibility connection warm and serves
these methods as JSON over a Unix socket; zen-agent (command line) and
zen-agent-mcp (Model Context Protocol, for Hermes, Claude...) are thin
front ends. The design follows what makes computer use fast and reliable:

* text, not pixels: apps are read through the accessibility interface, the
  way screen readers do; a window costs a few hundred tokens, not an image;
* stable element refs ("e12") that stay valid across snapshots, so an agent
  can act without looking again;
* declarative actions (set a field's text, toggle a switch to on, pick a
  menu path) instead of click-and-type sequences;
* every action reports what changed, so no extra look is needed to check;
* several actions in one call (`do`), each with an optional check, stopping
  at the first surprise;
* waiting on conditions instead of sleeping;
* shortcuts and app launching by name, which beat any pointing;
* a screenshot only as the last resort.
"""

import json
import urllib.parse
import mimetypes
import re
import math
import os
import shutil
import subprocess
import sys
import uuid
import struct
import threading
import time
import warnings

import gi

warnings.filterwarnings("ignore", category=DeprecationWarning)
gi.require_version("Atspi", "2.0")
from gi.repository import Atspi, GLib  # noqa: E402

RUNTIME_DIR = os.environ.get("XDG_RUNTIME_DIR", f"/run/user/{os.getuid()}")
WINDOWS_FILE = os.path.join(RUNTIME_DIR, "zen-windows.json")
SHELL_FILE = os.path.join(RUNTIME_DIR, "zen-shell.json")
NOTIFICATIONS_FILE = os.path.join(RUNTIME_DIR, "zen-notifications.json")
LAYOUTS_FILE = os.path.expanduser("~/.config/zen-desktop/layouts.json")
# buttons and commands that can't be undone: the agent asks first (confirm=true)
RISKY_LABEL = re.compile(
    r"^\W*((delete|remove|erase|send|post|publish|pay|buy|purchase|checkout|"
    r"place order|order now|empty trash|move to trash|discard|don.t save|"
    r"close without saving|format|wipe|uninstall|factory reset|reset all|"
    r"reset settings|unsubscribe|transfer|submit payment)\b|(order|reset)\W*$)",
    re.IGNORECASE)
RISKY_COMMAND = re.compile(
    r"(^|[;&|]\s*|sudo\s+)(rm|rmdir|shred|dd|mkfs\S*|wipefs|truncate|shutdown|reboot|"
    r"poweroff|halt|kill|pkill|killall|chmod\s+-R|chown\s+-R|git\s+(push|reset\s+--hard|clean))\b"
    r"|>\s*/dev/sd|mv\s+\S+\s+/dev/null")
# folders that are never what people look for (code, caches, packages)
SKIP_PARTS = {"node_modules", "__pycache__", "site-packages", "venv", ".venv", "snap",
              "target", "build", "dist", ".git", ".cache", "Library", "UnrealEngine"}
TOLD_FILE = os.path.join(RUNTIME_DIR, "zen-agent-told.json")  # what watches told the user
REMINDERS_FILE = os.path.expanduser("~/.config/zen-desktop/reminders.json")
ZEN_SAY = os.path.join(os.path.dirname(os.path.dirname(os.path.realpath(__file__))), "voice", "zen-say")
# a folder holding one of these is a code project: search only its top level
PROJECT_MARKERS = (".git", "package.json", "pyproject.toml", "Cargo.toml", "go.mod", "CMakeLists.txt")
# actions worth replaying (what changes something), journaled for macros
JOURNALED = {"click", "double_click", "right_click", "set_text", "type", "key", "toggle",
             "select", "set_value", "menu", "launch", "open", "browser", "fill", "window",
             "arrange", "scroll", "scroll_to", "click_text", "click_at", "layout", "focus", "files"}
OCR_WORKER = os.path.join(os.path.dirname(os.path.abspath(__file__)), "zen-ocr-worker")
CONTROL_FIFO = os.path.join(RUNTIME_DIR, "zen-control")
HOME = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ZEN_TYPE = os.path.join(HOME, "zen-type", "zen-type")
ZEN_OPEN = os.path.join(HOME, "zen-open", "zen-open")
ZEN_NOTE = os.path.join(HOME, "notes", "zen-note")
FORK = os.path.dirname(HOME)
SNAP = os.path.join(FORK, "tools", "snap.sh")
DATA_DIR = os.path.join(os.path.expanduser("~"), ".local", "share", "zen-agent")
MACROS_FILE = os.path.join(DATA_DIR, "macros.json")
ACTIVITY_FILE = os.path.join(RUNTIME_DIR, "zen-agent-activity.json")

# what the top bar says while an AI acts (method -> verb)
ANNOUNCED = {
    "click": "Clicking", "double_click": "Opening", "right_click": "Right-clicking",
    "click_at": "Clicking", "set_text": "Typing into", "type": "Typing",
    "key": "Pressing", "toggle": "Switching", "select": "Selecting",
    "set_value": "Setting", "menu": "Choosing", "scroll": "Scrolling",
    "scroll_to": "Scrolling to", "focus": "Focusing", "launch": "Opening",
    "open": "Opening", "window": "Arranging", "arrange": "Arranging",
    "snapshot": "Reading", "read": "Reading", "state": "Looking around",
    "find": "Looking for", "wait": "Waiting for", "macro": "Running",
    "browser": "Browsing", "fill": "Filling in", "undo": "Undoing",
    "ocr": "Reading", "click_text": "Clicking", "wait_text": "Watching",
    "layout": "Arranging windows", "files": "Files:", "note": "Pinning a note",
}

# everyday names for apps whose ids say something else
ALIASES = {
    "files": "nautilus", "file manager": "nautilus", "finder": "nautilus",
    "browser": "chrome", "web": "chrome", "google": "chrome",
    "terminal": "kitty", "console": "kitty", "shell": "kitty",
    "editor": "texteditor", "text editor": "texteditor", "notes": "texteditor",
    "settings": "settings", "calculator": "calculator", "hermes": "hermes",
    "assistant": "hermes", "ask": "hermes",
}

SHELL_APP_IDS = {"dev.atrium.Bar", "dev.atrium.Home"}
# methods that only read the window log, run outside the daemon's lock
LOCKLESS = {"events"}
ASSISTANT_APP_ID = "dev.atrium.Atrium"
AGENT_APP_PREFIX = "dev.atrium.Agent."  # the other agents' panels, docked beside Atrium
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.realpath(__file__))),
                                "agents"))
import agents as agent_board  # noqa: E402


def is_agent_panel(app_id):
    """Atrium's panel or another agent's: not an app to work in."""
    app_id = app_id or ""
    return app_id == ASSISTANT_APP_ID or app_id.startswith(AGENT_APP_PREFIX)
POINTED_RECENT = 15  # seconds a window counts as "this" after the ray leaves it
LOCKED_FILE = os.path.join(
    os.environ.get("XDG_RUNTIME_DIR", f"/run/user/{os.getuid()}"), "zen-locked")
HIDDEN_APPS = {"zen-bar", "xdg-desktop-portal-gtk", "zen-home", "zen-hermes"}

MAX_NODES = 6000
DEFAULT_LINES = 150

ACTIONABLE = {
    "push button", "toggle button", "check box", "radio button", "menu item",
    "check menu item", "radio menu item", "link", "combo box", "page tab",
    "list item", "table cell", "tree item", "spin button", "slider", "switch",
    "button", "menu", "icon", "push button menu", "table row", "toggle",
}
EDITABLE = {"entry", "text", "password text", "search box", "editbar",
            "terminal", "spin button"}
TEXTUAL = {"label", "static", "heading", "paragraph", "caption", "status bar",
           "notification", "alert", "document text", "section", "text",
           "description term", "description value", "info bar", "tooltip"}
ROWS = {"table row", "list item", "tree item", "row", "tree table row"}
CLICK_ACTIONS = ("click", "press", "activate", "jump", "toggle", "open",
                 "select", "default")


class AgentError(Exception):
    """A problem the agent should hear about in plain words."""


# --------------------------------------------------------------- helpers

def _safe(fn, default=None):
    try:
        return fn()
    except Exception:  # noqa: BLE001  (apps vanish mid-call all the time)
        return default


def role_of(node):
    return _safe(lambda: node.get_role_name() or "", "")


def name_of(node):
    def get():
        name = (node.get_name() or "").strip()
        if not name:
            name = (node.get_description() or "").strip()
        return " ".join(name.split())
    return _safe(get, "")


def states_of(node):
    return _safe(node.get_state_set)


def has(states, state):
    return states is not None and states.contains(state)


def text_of(node, limit=400):
    def get():
        if node.get_text_iface() is None:
            return ""
        # Atspi.Text.get_text, not Accessible.get_text (a different method)
        count = Atspi.Text.get_character_count(node)
        return Atspi.Text.get_text(node, 0, min(count, limit))
    return _safe(get, "") or ""


def value_of(node):
    def get():
        value = node.get_value_iface()
        if value is None:
            return None
        return value.get_current_value()
    return _safe(get)


def squash(text):
    return "".join(c for c in (text or "").lower() if c.isalnum())


def node_key(node):
    """Something that names the same element across walks."""
    def get():
        return (node.app.bus_name if node.app else "", node.path)
    return _safe(get)


def read_json(path, default):
    try:
        with open(path) as file:
            return json.load(file)
    except (OSError, ValueError):
        return default


def human_size(size):
    for unit in ("B", "KB", "MB", "GB"):
        if size < 1024 or unit == "GB":
            return f"{size:.0f} {unit}" if unit == "B" else f"{size:.1f} {unit}"
        size /= 1024


def plain_lines(text):
    """A rendered window's text lines that aren't controls (labels, messages)."""
    return [line.strip() for line in text.splitlines()
            if line.strip() and not re.match(r"\s*e\d+ ", line)
            and not line.startswith("window ")]


def write_json(path, value):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    tmp = path + ".tmp"
    with open(tmp, "w") as file:
        json.dump(value, file, indent=1)
    os.replace(tmp, path)


def run(args, timeout=10, env=None, input_text=None):
    result = subprocess.run(args, capture_output=True, text=True, timeout=timeout,
                            env=env, input=input_text)
    return result.returncode, result.stdout, result.stderr


# --------------------------------------------------------------- agent

class Agent:
    def __init__(self):
        Atspi.init()
        self.refs = {}       # "e12" -> Accessible
        self.ref_of = {}     # node_key -> "e12"
        self.next_ref = 1
        self.last_snapshot = {}  # window key -> {ref: line}
        self.last_press = {}  # element key -> time of its last click
        self.methods = {
            name[3:]: getattr(self, name) for name in dir(self)
            if name.startswith("do_")
        }
        self.ocr_worker = None
        self.ocr_lock = threading.Lock()
        self.lock = threading.Lock()   # the daemon replaces it with its own
        self.watches = {}
        self.watch_seq = 0
        self.load_reminders()
        self.last_text = {}    # window id -> its plain text lines at the last look
        self.layout_history = []
        self.journal = []      # (time, step) of actions that worked, for macros
        self.journal_marks = []  # when recent requests began  # (what was done, {id: pose}, tiling) before each change
        self.event_log = []   # (seq, time, text)
        self.event_seq = 0
        self.event_cond = threading.Condition()
        threading.Thread(target=self.watch_windows, daemon=True).start()

    # ---- dispatch

    def call(self, method, params):
        handler = self.methods.get(method)
        if handler is None:
            raise AgentError(f"unknown method {method!r}; try 'help'")
        if method not in ("help", "lock_screen") and os.path.exists(LOCKED_FILE):
            raise AgentError(
                "The screen is locked. Only the user can unlock it, with their "
                "password; nothing on the desktop can be read or changed until then.")
        params = dict(params or {})
        handler = self.methods.get(method)
        if handler is not None and "window" in handler.__code__.co_varnames \
                and "window" not in params:
            for alias in ("id", "window_id", "wid"):
                if alias in params and alias not in handler.__code__.co_varnames:
                    params["window"] = params.pop(alias)
        self.pump()
        confirmed = bool(params.pop("confirm", False))
        if not confirmed:
            self.check_risky(method, params)
        if method in ("window", "arrange") and params.get("action") not in ("focus", "close"):
            self.remember_layout(f"{method} {params.get('action') or params.get('layout') or ''}".strip())
        try:
            self.focus_before = (self.current_window() or {}).get("id")
        except Exception:
            self.focus_before = None
        self.conflict = None
        if method in ANNOUNCED and not (method == "files" and params.get("action", "list") in ("list", "search", "recent", "info")):
            _safe(lambda: self.announce(method, params))
        if self.conflict and not confirmed:
            other, wid = self.conflict
            raise AgentError(
                f"{other} is working in that window (window {wid}) right now. Leave it to them: "
                f"use another window, or message them with agents action=message to=\"{other}\". "
                "Only if the user asked you to act there anyway, repeat with confirm=true.")
        step = self.journal_step(method, params) if method in JOURNALED else None
        result = handler(**params)
        if step is not None and not (isinstance(result, str) and " FAILED" in result):
            self.journal.append((time.time(), step))
            del self.journal[:-100]
        return result

    def check_risky(self, method, params):
        """Stops actions that can't be undone (deleting, sending, paying,
        discarding work, destructive commands) until the user agrees: the
        caller asks them, then repeats the call with confirm=true."""
        label = None
        if method in ("click", "double_click") and params.get("ref") is not None:
            try:
                label = name_of(self.node(params["ref"]))
            except AgentError:
                return  # the action itself will report the problem
        elif method == "click_text":
            label = str(params.get("text", ""))
        elif method == "key":
            keys = str(params.get("keys", "")).lower().replace(" ", "")
            if keys in ("shift+delete", "delete") and self.focused_app() == "nautilus":
                label = "Delete (files)"
        elif method == "files" and params.get("action") == "trash":
            label = f"Delete {params.get('path')}"
        elif method == "shell":
            command = str(params.get("command", ""))
            if RISKY_COMMAND.search(command):
                raise AgentError(
                    f"CONFIRM FIRST: the command {command[:80]!r} can't be undone. Ask the "
                    "user, and only if they agree repeat the call with confirm=true.")
            return
        if label and RISKY_LABEL.search(label):
            raise AgentError(
                f"CONFIRM FIRST: {label!r} can't be undone (it deletes, sends, pays or "
                "discards). Ask the user in one short question, and only if they say "
                "yes repeat the same call with confirm=true.")

    def focused_app(self):
        try:
            return ((self.current_window() or {}).get("app_id") or "").split(".")[-1].lower()
        except Exception:  # noqa: BLE001
            return ""

    def journal_step(self, method, params):
        """The call as a replayable step: refs become control names and
        window ids app names, which still mean the same thing later."""
        args = {k: v for k, v in params.items() if k != "observe"}
        ref = args.get("ref")
        if isinstance(ref, str) and ref in self.refs:
            name = _safe(lambda: name_of(self.refs[ref]), "")
            if name:
                args["ref"] = name
        window = args.get("window")
        if window is not None and str(window).isdigit():
            try:
                w = self.find_zen_window(window)
                args["window"] = (w.get("app_id") or "").split(".")[-1].lower() or window
            except AgentError:
                pass
        if method == "do":
            return None  # its steps are journaled one by one
        return {method: args}

    def do_mark(self):
        """Start of a new request: `macro save` without steps takes the
        actions after the latest mark."""
        self.journal_marks = (self.journal_marks + [time.time()])[-5:]
        return "marked"

    def settle(self, least=0.15, most=0.6, quiet=0.12):
        """Wait until the app has shown the result of an action: at least
        `least` seconds, then until its change events stop for `quiet`."""
        context = GLib.MainContext.default()
        start = last_event = time.time()
        while True:
            now = time.time()
            if context.pending():
                context.iteration(False)
                last_event = now
                continue
            if now - start >= most or (now - start >= least and now - last_event >= quiet):
                return
            time.sleep(0.01)

    def pump(self):
        """Handle the accessibility events that arrived since the last call:
        they keep the library's cache (children, names, states) current.
        Without this, a long-running daemon reads what apps showed long ago."""
        context = GLib.MainContext.default()
        for _ in range(10000):
            if not context.pending():
                break
            context.iteration(False)

    def announce(self, method, params):
        """Shows the user what the AI is doing: a line in the top bar, and a
        focus ring on the window it works in."""
        verb = ANNOUNCED[method]
        if method == "browser":
            act = params.get("action", "state")
            verb = {"go": "Opening", "new": "Opening", "text": "Reading", "links": "Reading links on",
                    "tab": "Switching tab in", "close": "Closing tab in", "back": "Going back in",
                    "forward": "Going forward in", "reload": "Reloading"}.get(act, "Looking at")
            target = params.get("url") or ""
            window = params.get("window")
            if not window:
                browsers = sorted((w for w in self.zen_windows() if any(
                    b in (w.get("app_id") or "").lower() for b in self.BROWSERS)),
                    key=lambda w: not w.get("focused"))
                window = browsers[0]["id"] if browsers else None
            params = {"window": window} if window else {}
            if target:
                verb = f"{verb} {target[:40]} in"
        if method == "window":
            verb = {"place": "Moving", "resize": "Resizing", "zoom": "Zooming",
                    "focus": "Switching to", "front": "Bringing forward",
                    "close": "Closing"}.get(params.get("action"), "Arranging")
            params = {k: v for k, v in params.items() if k != "action"}
        target, wid = "", None
        ref = params.get("ref")
        if isinstance(ref, str) and ref in self.refs:
            node = self.refs[ref]
            target = f"“{name_of(node)[:30]}”" if name_of(node) else role_of(node)
            wid = self.window_of_node(node)
        elif ref:
            target = f"“{str(ref)[:30]}”"
        for key in ("text", "keys", "app", "target", "path", "query", "name", "action"):
            if not target and params.get(key):
                value = params[key]
                value = " ".join(value) if isinstance(value, list) else str(value)
                value = value.replace("\r", "").replace("\n", "⏎")  # one line in the bar
                target = f"“{value[:30]}”" if key != "action" else value
        if wid is None and method not in ("launch", "open", "files", "shell", "notify", "note",
                                          "volume", "media", "clipboard", "macro", "layout"):
            w = _safe(lambda: self.find_zen_window(params.get("window")))
            wid = w["id"] if w else None
        where = ""
        if wid is not None:
            w = next((x for x in self.zen_windows() if x["id"] == wid), None)
            if w:
                where = " · " + app_label(w)
                _safe(lambda: self.zen(f"attend {wid} 1500", settle=0))
        if not target and where:
            text = f"{verb} {where[3:]}"  # "Moving Files", not "Moving · Files"
        else:
            text = f"{verb} {target}".strip() + where
        if wid is not None and method not in ("launch", "open"):
            # the agents' board: another agent working in this window?
            other = _safe(lambda: agent_board.using_window(wid, besides=getattr(self, "by", None)))
            if other:
                self.conflict = (other, wid)
                return
            _safe(lambda: agent_board.note_window(getattr(self, "by", None), wid))
        tmp = ACTIVITY_FILE + ".tmp"
        with open(tmp, "w") as file:
            json.dump({"text": text, "ts": time.time(), "window": wid,
                       "by": getattr(self, "by", None)}, file)
        os.replace(tmp, ACTIVITY_FILE)

    # ---- refs

    def ref_for(self, node):
        key = node_key(node)
        if key is None:
            return None
        ref = self.ref_of.get(key)
        if ref is None:
            if len(self.refs) > 50000:
                self.refs.clear()
                self.ref_of.clear()
            ref = f"e{self.next_ref}"
            self.next_ref += 1
            self.ref_of[key] = ref
        self.refs[ref] = node
        return ref

    # ---- windows (from Zen) and their accessible counterparts

    def zen_windows(self, include_shell=False):
        windows = read_json(WINDOWS_FILE, [])
        if not include_shell:
            windows = [w for w in windows if w.get("app_id") not in SHELL_APP_IDS]
        return windows

    def current_window(self):
        """The window the user (or agent) works in: the focused one, or while
        the assistant panel has focus, the one used last before it."""
        windows = [w for w in self.zen_windows() if not is_agent_panel(w.get("app_id"))]
        if not windows:
            return None
        focused = next((w for w in windows if w.get("focused")), None)
        if focused:
            return focused
        latest = max(windows, key=lambda w: w.get("focused_at", 0))
        return latest if latest.get("focused_at", 0) > 0 else windows[-1]

    def pointed_window(self):
        """The app window the controller's ray is on, or was on in the last
        few seconds (what "this" means when the user speaks)."""
        apps = [w for w in self.zen_windows() if w.get("kind", "app") == "app"
                and not is_agent_panel(w.get("app_id"))]
        now = next((w for w in apps if w.get("pointed")), None)
        if now is not None:
            return now
        recent = [w for w in apps if 0 < time.time() - (w.get("pointed_left") or 0) < POINTED_RECENT]
        return max(recent, key=lambda w: w["pointed_left"]) if recent else None

    def find_zen_window(self, window=None):
        """A Zen window by id, by app or title words, "this" (the one the
        user points at), or the current one."""
        if window in (None, "", "current"):
            found = self.current_window()
            if found is None:
                raise AgentError("no windows are open")
            return found
        if str(window).lower().strip() in ("this", "that", "pointed"):
            found = self.pointed_window()
            if found is not None:
                return found
            window = "current"
            return self.find_zen_window(window)
        spoken = str(window).lower().strip().replace("the one on the ", "").replace("on the ", "")
        if spoken in ("left", "right", "ahead", "far left", "far right", "behind", "in front"):
            spoken = "ahead" if spoken == "in front" else spoken
            # "left" also takes a window far left when none is merely left
            for wanted_sides in ((spoken,), (spoken, "far " + spoken)):
                apps = [w for w in self.zen_windows() if side_of(w) in wanted_sides]
                if apps:
                    return max(apps, key=lambda w: w.get("focused_at", 0))
            raise AgentError(f"no window on the {spoken}; see 'windows'")
        windows = self.zen_windows(include_shell=True)
        if isinstance(window, int) or (isinstance(window, str) and window.isdigit()):
            for w in windows:
                if w["id"] == int(window):
                    return w
            raise AgentError(f"no window {window}; see 'windows'")
        wanted = str(window).lower().strip()
        wanted = ALIASES.get(wanted, wanted)
        scored = []
        for w in windows:
            app, title = (w.get("app_id") or "").lower(), (w.get("title") or "").lower()
            app = app.replace("-", "")
            bare = wanted.replace("-", "")  # "nvidia-settings" names app id nvidiasettings too
            if bare == app or bare == app.split(".")[-1]:
                scored.append((0, -w.get("focused_at", 0), w))
            elif bare in app:
                scored.append((1, -w.get("focused_at", 0), w))
            elif wanted in title:
                scored.append((2, -w.get("focused_at", 0), w))
        if not scored:
            names = ", ".join(f'{w["id"]} {w.get("app_id")}' for w in self.zen_windows())
            raise AgentError(f"no window matches {window!r}; open: {names}")
        # a window some program drives (a bot's browser) only when nothing else fits
        scored.sort(key=lambda s: (is_automated(s[2]),) + s[:2])
        if is_automated(scored[0][2]):
            w = scored[0][2]
            raise AgentError(f"window {w['id']} ({w.get('app_id')}) is run by another program "
                             f"(a bot's browser): leave it alone, or name it by id if the user "
                             f"really means it. For browsing, launch a browser of your own.")
        return scored[0][2]

    def accessible_apps(self):
        desktop = Atspi.get_desktop(0)
        for i in range(_safe(desktop.get_child_count, 0)):
            app = _safe(lambda i=i: desktop.get_child_at_index(i))
            if app is not None and name_of(app) not in HIDDEN_APPS:
                yield app

    def accessible_window(self, zen_window):
        """The accessible window object showing a Zen window."""
        pid = zen_window.get("pid") or 0
        app_id = zen_window.get("app_id") or ""
        title = (zen_window.get("title") or "").strip()
        apps = list(self.accessible_apps())
        candidates = [a for a in apps if pid and _safe(a.get_process_id) == pid]
        if not candidates:
            last = squash(app_id.split(".")[-1])
            candidates = [a for a in apps if squash(name_of(a)) == squash(app_id)
                          or (len(last) > 3 and last in squash(name_of(a)))]
        best = None
        for app in candidates:
            for j in range(_safe(app.get_child_count, 0)):
                win = _safe(lambda j=j: app.get_child_at_index(j))
                if win is None:
                    continue
                if title and name_of(win) == title:
                    return win
                states = states_of(win)
                if best is None or has(states, Atspi.StateType.ACTIVE):
                    best = win
        if best is None:
            raise AgentError(
                f"{app_id} can't be read as text (it doesn't use the accessibility "
                "interface, like most terminals and games). Use keys/type, or "
                "'screenshot' to see it.")
        return best

    # ---- reading

    def walk(self, root, limit_nodes=MAX_NODES, everything=False):
        """(kind, role, name, value, node, states) for each visible element
        worth listing, in reading order."""
        found = []
        seen = 0
        stack = [(root, 0)]
        while stack and seen < limit_nodes:
            node, depth = stack.pop()
            seen += 1
            states = states_of(node)
            if depth and states is not None and not has(states, Atspi.StateType.SHOWING):
                continue
            role, name = role_of(node), name_of(node)
            editable = role in EDITABLE and has(states, Atspi.StateType.EDITABLE)
            if role in ROWS and not editable:
                merged = self.merge_row(node, name)
                if merged is not None:
                    found.append(("row", role, merged[0], merged[1], node, states))
                    continue
            if editable:
                found.append(("field", role, name, text_of(node, 300), node, states))
            elif role in ACTIONABLE and (name or everything):
                found.append(("control", role, name, "", node, states))
            elif role in TEXTUAL or (everything and role not in ("filler", "panel")):
                words = name or " ".join(text_of(node).split())
                if words:
                    found.append(("text", role, words, "", node, states))
            count = _safe(node.get_child_count, 0)
            for k in reversed(range(min(count, 500))):
                child = _safe(lambda k=k: node.get_child_at_index(k))
                if child is not None:
                    stack.append((child, depth + 1))
        return found

    def merge_row(self, row, name):
        """A list/table row as one line: its texts joined, and the controls
        inside it (buttons, check boxes) as refs. None if the row is too big
        to fold (then its parts are listed one by one)."""
        pieces, controls = [], []
        stack = [(row, 0)]
        seen = 0
        while stack:
            node, depth = stack.pop()
            seen += 1
            if seen > 40:
                return None
            if depth:
                states = states_of(node)
                if states is not None and not has(states, Atspi.StateType.SHOWING):
                    continue
                r, n = role_of(node), name_of(node)
                if r in EDITABLE and has(states, Atspi.StateType.EDITABLE):
                    return None  # a row with a field: list it in full
                if r in ACTIONABLE and r not in ("table cell", "list item") and n:
                    controls.append((n, node, states, r))
                    continue
                words = n or (" ".join(text_of(node, 120).split()) if r in TEXTUAL else "")
                if words and words not in pieces and words not in name:
                    pieces.append(words[:80])
            count = _safe(node.get_child_count, 0)
            for k in reversed(range(min(count, 60))):
                child = _safe(lambda k=k: node.get_child_at_index(k))
                if child is not None:
                    stack.append((child, depth + 1))
        names = {c[0] for c in controls}
        pieces = [p for p in pieces if p not in names]
        text = " · ".join(([name] if name else []) + pieces[:6])
        if not text:
            return None
        return text, controls

    def describe(self, kind, role, name, value, node, states):
        """One line for an element, and its ref ('' for plain text)."""
        if kind == "text":
            return "", "   " + name[:200]
        ref = self.ref_for(node) or "?"
        flags = []
        if has(states, Atspi.StateType.FOCUSED):
            flags.append("focused")
        if role in ("check box", "toggle button", "switch", "radio button",
                    "check menu item", "radio menu item", "toggle"):
            flags.append("on" if has(states, Atspi.StateType.CHECKED)
                         or has(states, Atspi.StateType.PRESSED) else "off")
        if has(states, Atspi.StateType.SELECTED):
            flags.append("selected")
        if has(states, Atspi.StateType.EXPANDABLE):
            flags.append("expanded" if has(states, Atspi.StateType.EXPANDED) else "collapsed")
        if states is not None and not has(states, Atspi.StateType.SENSITIVE):
            flags.append("disabled")
        if kind == "row":
            line = f'{ref} {role} "{name[:220]}"'
            extras = []
            for n, sub, sub_states, r in value:
                sub_ref = self.ref_for(sub) or "?"
                mark = ""
                if r in ("check box", "toggle button", "switch"):
                    mark = " on" if has(sub_states, Atspi.StateType.CHECKED) or \
                        has(sub_states, Atspi.StateType.PRESSED) else " off"
                extras.append(f"{n[:30]}{mark}={sub_ref}")
            if extras:
                line += " {" + ", ".join(extras[:5]) + "}"
            if flags:
                line += " [" + ", ".join(flags) + "]"
            return ref, line
        line = f'{ref} {role} "{name[:150]}"'
        if kind == "field":
            line += f' = "{" ".join(value.split())[:200]}"'
        elif role in ("slider", "spin button", "progress bar", "scroll bar"):
            current = value_of(node)
            if current is not None:
                line += f" = {current:g}"
        if flags:
            line += " [" + ", ".join(flags) + "]"
        return ref, line

    def render(self, zen_window, root, query=None, max_lines=DEFAULT_LINES,
               everything=False, offset=0):
        items = self.walk(root, everything=everything)
        if query is not None and query != "":
            q = str(query).lower()
            items = [i for i in items if q in i[2].lower()
                     or (isinstance(i[3], str) and q in i[3].lower()) or q == i[1]]
        lines, table = [], {}
        last_text = None
        for item in items:
            ref, line = self.describe(*item)
            if not ref:
                if last_text and item[2] in last_text:
                    continue  # a label that repeats the control above it
            last_text = item[2]
            lines.append(line)
            if ref:
                table[ref] = line
        total = len(lines)
        shown = lines[offset:offset + max_lines]
        header = window_line(zen_window)
        text = header + "\n" + "\n".join(shown)
        if offset + max_lines < total:
            text += (f"\n... {total - offset - max_lines} more lines "
                     f"(offset={offset + max_lines}, or query=...)")
        return text, table

    # ================================================== public methods

    def do_help(self):
        """List every method with its one-line description."""
        out = []
        for name in sorted(self.methods):
            doc = (self.methods[name].__doc__ or "").strip().splitlines()
            out.append(f"{name}: {doc[0] if doc else ''}")
        return "\n".join(out)

    def do_state(self):
        """Everything at a glance: open windows, the focused one, layout, and
        the focused window's elements. Start here."""
        shell = read_json(SHELL_FILE, {})
        windows = self.zen_windows()
        parts = ["Windows:"]
        for w in windows:
            parts.append("  " + window_line(w))
        parts.append(f"Auto-arrange: {'on' if shell.get('tiling') else 'off'}")
        try:
            parts.append("")
            parts.append(self.do_snapshot(max_lines=80))
        except AgentError as error:
            parts.append(str(error))
        return "\n".join(parts)

    def do_overview(self, lines=4):
        """Every open window with a few lines of what it shows (text, not
        controls), in one call: for requests that name a window by its
        content ("the one about invoices", "close the error")."""
        out = []
        lines = int(lines)
        for w in self.zen_windows():
            if w.get("kind", "app") != "app" or is_agent_panel(w.get("app_id")):
                continue
            out.append(window_line(w))
            text = self.terminal_text(w)
            if text is not None:
                body = [line.strip() for line in text.splitlines()
                        if sum(ch.isalnum() for ch in line) >= 4][-lines:]
            else:
                try:
                    root = self.accessible_window(w)
                    rendered, table = self.render(w, root, max_lines=300)
                except AgentError:
                    out.append("    (no text: use ocr or screenshot)")
                    continue
                title = (w.get("title") or "").strip()
                body = [line for line in plain_lines(rendered) if len(line) > 2 and line != title]
                if len(body) < lines:  # little plain text: what its items are called
                    for line in table.values():
                        m = re.match(r'e\d+ ([a-z ]+) "(.*?)"(?: = "(.*?)")?', line)
                        said = m and (m.group(2) or m.group(3) or "")
                        if (said and m.group(1) not in ("button", "toggle button", "menu item",
                                                        "push button", "tab", "menu")
                                and said not in body):
                            body.append(said)
                        if len(body) >= lines:
                            break
                body = body[:lines]
            out.extend("    " + line[:120] for line in body)
        return "\n".join(out) or "no windows"

    def do_windows(self):
        """Open windows: id, app, title, size in pixels, focus."""
        return "\n".join(window_line(w) for w in self.zen_windows()) or "no windows"

    def terminal_text(self, zen_window, extent="screen"):
        """A kitty terminal's text (extent: screen | all | last_cmd_output),
        through its private remote-control socket; None if it has none."""
        if "kitty" not in (zen_window.get("app_id") or "").lower():
            return None
        socket = os.path.join(RUNTIME_DIR, f"kitty-{zen_window.get('pid')}")
        kitty = shutil.which("kitty")
        if not kitty or not os.path.exists(socket):
            return None
        code, out, _err = run([kitty, "@", "--to", f"unix:{socket}", "get-text",
                               "--extent", extent], timeout=5)
        if code:
            return None
        lines = [line.rstrip() for line in out.splitlines()]
        while lines and not lines[-1]:
            lines.pop()
        return "\n".join(lines)

    def do_snapshot(self, window=None, query=None, max_lines=DEFAULT_LINES,
                    offset=0, everything=False):
        """A window's elements as text, each control with a ref like e12 to act
        on (for a terminal: its screen text). window: id, app or title words
        (default: the focused one); query: only lines containing these words;
        everything: list unnamed parts too."""
        zen_window = self.find_zen_window(window)
        screen = self.terminal_text(zen_window)
        if screen is not None:
            lines = screen.splitlines()
            if query:
                lines = [line for line in lines if str(query).lower() in line.lower()]
            lines = lines[-int(max_lines):]
            return (window_line(zen_window) + "  (terminal: type and key act on it)\n"
                    + "\n".join(lines))
        root = self.accessible_window(zen_window)
        text, table = self.render(zen_window, root, query, int(max_lines),
                                  bool(everything), int(offset))
        if not query and not offset:
            self.last_snapshot[zen_window["id"]] = table
            if len(text.splitlines()) < int(max_lines):  # the whole window: a baseline
                self.last_text[zen_window["id"]] = plain_lines(text)
        return text

    def do_find(self, query, window=None, role=None, limit=20):
        """Elements whose name or text contains `query` (any window if
        window='all'), best matches first, with refs."""
        query = str(query)
        q = query.lower()
        targets = (self.zen_windows() if window == "all"
                   else [self.find_zen_window(window)])
        results = []
        for zen_window in targets:
            root = _safe(lambda zw=zen_window: self.accessible_window(zw))
            if root is None:
                continue
            for item in self.walk(root):
                kind, r, name, value = item[:4]
                if kind == "text" and window != "all":
                    pass
                if role and r != role:
                    continue
                hay = f"{name} {value if isinstance(value, str) else ''}".lower()
                if q not in hay:
                    continue
                score = 0 if name.lower() == q else (1 if name.lower().startswith(q) else 2)
                if kind == "text":
                    score += 3
                    ref, line = self.ref_for(item[4]) or "?", f'{self.ref_for(item[4])} {r} "{name[:150]}"'
                else:
                    ref, line = self.describe(*item)
                results.append((score, zen_window["id"], line))
        results.sort(key=lambda r: r[0])
        if not results:
            return f"nothing matches {query!r}"
        return "\n".join(f"[window {wid}] {line}" for _s, wid, line in results[:int(limit)])

    def do_read(self, ref=None, window=None, max_chars=20000):
        """The full text of an element (a document, a page, a long label), or
        of the whole focused window when no ref is given."""
        if ref:
            node = self.node(ref)
            text = text_of(node, int(max_chars))
            if text.strip():
                return text
            root = node
        else:
            zen_window = self.find_zen_window(window)
            everything_text = self.terminal_text(zen_window, "all")
            if everything_text is not None:
                return everything_text[-int(max_chars):]
            root = self.accessible_window(zen_window)
        chunks = []
        size = 0
        for kind, role, name, value, node, states in self.walk(root, everything=True):
            piece = value if kind == "field" else name
            if not piece or (chunks and chunks[-1] == piece):
                continue
            chunks.append(piece)
            size += len(piece)
            if size > int(max_chars):
                break
        return "\n".join(chunks)[:int(max_chars)]

    def do_inspect(self, ref):
        """Details of one element: role, name, states, value, actions, text."""
        node = self.node(ref)
        states = states_of(node)
        state_names = []
        if states is not None:
            for s in Atspi.StateType.__enum_values__.values():
                if states.contains(s):
                    state_names.append(s.value_nick)
        action = _safe(node.get_action_iface)
        actions = []
        if action is not None:
            actions = [_safe(lambda k=k: action.get_action_name(k), "")
                       for k in range(_safe(action.get_n_actions, 0))]
        info = {
            "ref": ref, "role": role_of(node), "name": name_of(node),
            "states": state_names, "actions": actions,
            "value": value_of(node), "text": text_of(node, 500),
            "children": _safe(node.get_child_count, 0),
        }
        component = _safe(node.get_component_iface)
        if component is not None:
            ext = _safe(lambda: component.get_extents(Atspi.CoordType.WINDOW))
            if ext is not None:
                info["box"] = [ext.x, ext.y, ext.width, ext.height]
        return json.dumps(info, ensure_ascii=False)

    # ---- acting on elements

    def node(self, ref):
        """An element by ref, or by exact/partial name in the focused window."""
        if isinstance(ref, str) and ref in self.refs:
            node = self.refs[ref]
            if _safe(node.get_role_name) is None:
                raise AgentError(f"{ref} is gone (the window changed); take a new snapshot")
            return node
        if isinstance(ref, str) and ref.startswith("e") and ref[1:].isdigit():
            raise AgentError(f"unknown ref {ref}; take a snapshot first")
        # a name: search the current window
        root = self.accessible_window(self.find_zen_window(None))
        wanted = str(ref).lower()
        exact, partial = None, None
        for kind, role, name, value, node, states in self.walk(root):
            if kind == "text":
                continue
            if name.lower() == wanted and exact is None:
                exact = node
            elif wanted in name.lower() and partial is None:
                partial = node
        found = exact or partial
        if found is None:
            raise AgentError(f"no control named {ref!r} in the focused window")
        self.ref_for(found)
        return found

    def observe(self, zen_window_id=None, settle=0.15):
        """What changed in a window since its last snapshot, briefly."""
        self.settle(settle)
        try:
            zen_window = self.find_zen_window(zen_window_id)
        except AgentError:
            zen_window = self.find_zen_window(None)
        focused = self.current_window()
        if focused and focused["id"] != zen_window["id"] and \
                focused["id"] != getattr(self, "focus_before", None):
            zen_window = focused  # a new window or dialog took over
        screen = self.terminal_text(zen_window)
        if screen is not None:
            tail = "\n".join(screen.splitlines()[-15:])
            return f"in: {window_line(zen_window)} (terminal, last lines):\n{tail}"
        try:
            root = self.accessible_window(zen_window)
        except AgentError as error:
            return f"now in: {window_line(zen_window)} ({error})"
        before = self.last_snapshot.get(zen_window["id"])
        plain_before = self.last_text.get(zen_window["id"])
        for attempt in range(2):
            text, table = self.render(zen_window, root, max_lines=100000)
            # plain text (labels, messages) has no ref: compare it line by line
            plain = plain_lines(text)
            new_text = []
            if plain_before is not None:
                left = list(plain_before)
                for line in plain:
                    if line in left:
                        left.remove(line)
                    else:
                        new_text.append(line)
            if before is None or attempt:
                break
            # look again a moment later: apps often show results (a sum, a
            # page, a saved message) after the first change, without telling
            self.settle(0.35, 0.6)
        self.last_snapshot[zen_window["id"]] = table
        self.last_text[zen_window["id"]] = plain
        if before is None:
            lines = list(table.values())
            more = f"\n... {len(lines) - 25} more (snapshot to see all)" if len(lines) > 25 else ""
            return f"now in: {window_line(zen_window)}\n" + "\n".join(lines[:25]) + more
        added = [table[r] for r in table if r not in before]
        changed = [table[r] for r in table if r in before and before[r] != table[r]]
        removed = [before[r] for r in before if r not in table]
        if not (added or changed or removed or new_text):
            return f"in: {window_line(zen_window)}; nothing visible changed"
        out = [f"in: {window_line(zen_window)}"]
        for label, lines in (("changed", changed), ("new", added), ("gone", removed),
                             ("text now shown", new_text)):
            if lines:
                out.append(f"{label} ({len(lines)}):")
                out.extend("  " + line for line in lines[:15])
                if len(lines) > 15:
                    out.append(f"  ... {len(lines) - 15} more")
        return "\n".join(out)

    def window_of_node(self, node):
        """The Zen window id an element is shown in."""
        app_pid = _safe(node.get_process_id)
        top = node
        for _ in range(60):
            parent = _safe(top.get_parent)
            if parent is None or role_of(parent) == "application":
                break
            top = parent
        title = name_of(top)
        same_pid = [w for w in self.zen_windows() if w.get("pid") == app_pid]
        for w in same_pid:
            if title and (w.get("title") or "").strip() == title:
                return w["id"]
        return same_pid[0]["id"] if same_pid else None

    def mark(self, node):
        """A ring where an element was clicked through its accessibility
        action (pointer clicks get one from zen())."""
        component = _safe(node.get_component_iface)
        box = _safe(lambda: component.get_extents(Atspi.CoordType.WINDOW)) if component else None
        wid = self.window_of_node(node)
        if box is not None and wid is not None and box.width > 0 and box.height > 0:
            _safe(lambda: self.zen(f"mark {wid} {box.x + box.width / 2:.0f} "
                                   f"{box.y + box.height / 2:.0f}", settle=0))

    def pointer(self, node, button=1, count=1):
        """A real pointer click in the middle of an element."""
        component = _safe(node.get_component_iface)
        box = _safe(lambda: component.get_extents(Atspi.CoordType.WINDOW)) if component else None
        wid = self.window_of_node(node)
        if box is None or wid is None or box.width <= 0 or box.height <= 0:
            return False
        self.zen(f"click {wid} {box.x + box.width / 2:.0f} {box.y + box.height / 2:.0f} "
                 f"{int(button)} {int(count)}", settle=0.05)
        return True

    def space_repeat(self, node, gap):
        """Apps drop a second press of the same control that comes too soon
        (or read two pointer clicks as a double-click): wait out the gap."""
        key = node_key(node)
        if key is None:
            return
        wait = gap - (time.time() - self.last_press.get(key, 0.0))
        if wait > 0:
            time.sleep(wait)
        now = time.time()
        if len(self.last_press) > 500:
            self.last_press = {k: t for k, t in self.last_press.items() if now - t < 5}
        self.last_press[key] = now

    def activate(self, node):
        """Click an element: its own click action, else a pointer click, else
        focus and Enter."""
        self.space_repeat(node, 0.3)
        if activate(node, keyboard=False):
            return True
        self.space_repeat(node, 0.5)
        if self.pointer(node):
            return True
        return activate(node, keyboard=True)

    def do_click(self, ref, observe=True):
        """Click (activate) a button, link, menu item, tab, list row... by ref
        or by name. Reports what changed."""
        node = self.node(ref)
        wid = self.window_of_node(node)
        described = f'{role_of(node)} "{name_of(node)}"'
        in_browser = role_of(node) == "link" and any(
            b in (w.get("app_id") or "").lower() for b in self.BROWSERS
            for w in self.zen_windows() if w["id"] == wid)
        if in_browser:
            _w, _r, address, doc, _t = self.browser_parts(wid)
            before = (text_of(address, 2000) if address is not None else None,
                      name_of(doc) if doc is not None else None)
        if not self.activate(node):
            raise AgentError(f"{described} can't be clicked")
        self.mark(node)
        result = f"clicked {described}"
        if in_browser:
            self.wait_page(wid, *before, timeout=10)
            return result + "\n" + self.browser_state(wid, text_chars=1200 if observe else 0)
        return result + ("\n" + self.observe(wid) if observe else "")

    def do_double_click(self, ref, observe=True):
        """Double-click an element with the pointer (opens files and rows)."""
        node = self.node(ref)
        wid = self.window_of_node(node)
        described = f'{role_of(node)} "{name_of(node)}"'
        if not self.pointer(node, count=2):
            raise AgentError(f'{role_of(node)} "{name_of(node)}" has no position on screen')
        return f'double-clicked {described}' + ("\n" + self.observe(wid) if observe else "")

    def do_right_click(self, ref, observe=True):
        """Right-click an element (context menus)."""
        node = self.node(ref)
        wid = self.window_of_node(node)
        described = f'{role_of(node)} "{name_of(node)}"'
        if not self.pointer(node, button=3):
            raise AgentError(f'{role_of(node)} "{name_of(node)}" has no position on screen')
        return f'right-clicked {described}' + ("\n" + self.observe(wid) if observe else "")

    def do_click_at(self, x, y, window=None, button=1, count=1, observe=True):
        """Click at pixel (x, y) inside a window's content (for canvases,
        images, apps that can't be read). button 1 left, 3 right; count 2 =
        double click."""
        w = self.find_zen_window(window)
        self.zen(f"click {w['id']} {float(x)} {float(y)} {int(button)} {int(count)}", settle=0.05)
        return f"clicked at {x},{y} in window {w['id']}" + (
            "\n" + self.observe(w["id"]) if observe else "")

    def capture(self, window):
        """(window, png path) of a fresh capture of one window's pixels."""
        w = self.find_zen_window(window)
        result = self.do_screenshot(window=w["id"])
        if "zen-capture" not in result and "click_at" not in result:
            raise AgentError("this Zen can't capture single windows yet")
        return w, result.split(" (")[0]

    def warm_ocr(self):
        """Start the OCR worker and read one small picture, so the first real
        read after login is as quick as the rest (0.9 s -> 0.45 s)."""
        try:
            from PIL import Image, ImageDraw
            path = os.path.join(RUNTIME_DIR, "zen-ocr-warm.png")
            picture = Image.new("RGB", (240, 60), "white")
            ImageDraw.Draw(picture).text((10, 20), "Zen 123", fill="black")
            picture.save(path)
            self.ocr_items(path)
        except Exception:  # noqa: BLE001 - a warm-up must never stop the daemon
            pass

    def ocr_items(self, path, invert=False):
        with self.ocr_lock:
            if self.ocr_worker is None or self.ocr_worker.poll() is not None:
                self.ocr_worker = subprocess.Popen(
                    [OCR_WORKER], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                    stderr=subprocess.DEVNULL, text=True, bufsize=1)
            self.ocr_worker.stdin.write(path + ("\tinvert" if invert else "") + "\n")
            self.ocr_worker.stdin.flush()
            items = json.loads(self.ocr_worker.stdout.readline() or "{}")
        if isinstance(items, dict):
            raise AgentError("OCR failed: " + items.get("error", "no answer"))
        return items

    def do_ocr(self, window=None, query=None):
        """Read a window's text from its pixels, for apps that can't be read
        otherwise (games, canvases, some Electron apps, remote desktops).
        Each line: text @ x,y (its center, in click_at coordinates). With
        `query`: only text containing it. About 0.5 s."""
        w, path = self.capture(window)
        items = self.ocr_items(path)
        if query:
            q = str(query).lower()
            items = [i for i in items if q in i["text"].lower()]
        if not items:
            return f"no text{' matching ' + repr(query) if query else ''} in window {w['id']}"
        return "\n".join(f'"{i["text"]}" @ {i["x"]},{i["y"]}' for i in items)

    def do_wait_text(self, text, window=None, timeout=15, gone=False):
        """Wait until `text` shows in a window's pixels (OCR), or with
        gone=true until it disappears: for games, installers, progress in
        apps that can't be read. Checks about twice a second."""
        q = str(text).strip().lower()
        deadline = time.time() + float(timeout)
        while True:
            w, path = self.capture(window)
            items = self.ocr_items(path)
            hit = next((i for i in items if q in i["text"].lower()), None)
            if (hit is not None) != bool(gone):
                if gone:
                    return f"{text!r} is gone from window {w['id']}"
                return f'"{hit["text"]}" appeared at {hit["x"]},{hit["y"]} in window {w["id"]}'
            if time.time() > deadline:
                raise AgentError(f"timed out after {timeout} s: {text!r} "
                                 f"{'still there' if gone else 'not seen'} in window {w['id']}")
            time.sleep(0.3)

    def do_click_text(self, text, window=None, nth=1, button=1, count=1, observe=True):
        """Find text in a window's pixels (OCR) and click its center: for
        buttons and labels in apps that can't be read. Prefers an exact
        match; `nth` picks among several (top to bottom). Words and digits
        read well; lone symbols (=, arrows) often don't: press keys instead."""
        w, path = self.capture(window)
        items = self.ocr_items(path)
        q = str(text).strip().lower()
        q = {"×": "x", "*": "x"}.get(q, q)  # OCR reads the times sign as x
        exact = [i for i in items if i["text"].strip().lower() == q]
        partial = [i for i in items if q in i["text"].lower()]
        matches = exact or partial
        if not matches:
            again = self.ocr_items(path, invert=True)
            matches = ([i for i in again if i["text"].strip().lower() == q]
                       or [i for i in again if q in i["text"].lower()])
        if not matches:
            seen = ", ".join(repr(i["text"]) for i in items[:25])
            raise AgentError(f"no {text!r} on screen in window {w['id']}; I see: {seen}")
        target = matches[min(max(int(nth), 1), len(matches)) - 1]
        self.zen(f"click {w['id']} {target['x']} {target['y']} {int(button)} {int(count)}", settle=0.05)
        return (f'clicked "{target["text"]}" at {target["x"]},{target["y"]} in window {w["id"]}'
                + ("\n" + self.observe(w["id"]) if observe else ""))

    def do_scroll(self, amount=5, ref=None, window=None, observe=True):
        """Scroll a window (or the area under an element): amount in wheel
        steps, positive = down, negative = up."""
        if ref:
            node = self.node(ref)
            component = _safe(node.get_component_iface)
            box = _safe(lambda: component.get_extents(Atspi.CoordType.WINDOW)) if component else None
            wid = self.window_of_node(node)
            if box is None or wid is None:
                raise AgentError("that element has no position")
            x, y = box.x + box.width / 2, box.y + box.height / 2
        else:
            w = self.find_zen_window(window)
            wid, x, y = w["id"], w.get("width", 400) / 2, w.get("height", 300) / 2
        self.zen(f"scroll {wid} {x:.0f} {y:.0f} {int(amount)}", settle=0.1)
        return f"scrolled {amount}" + ("\n" + self.observe(wid) if observe else "")

    def do_set_text(self, ref, text, submit=False, observe=True):
        """Replace a text field's content in one step (faster and surer than
        typing). submit=true presses Enter after."""
        node = self.node(ref)
        wid = self.window_of_node(node)
        component = _safe(node.get_component_iface)
        if component is not None:
            _safe(component.grab_focus)
        editable = _safe(node.get_editable_text_iface)
        done = editable is not None and _safe(lambda: editable.set_text_contents(text), False)
        if not done:
            # select all and type over it
            self.keys(["ctrl+a"])
            self.type_text(text)
        if submit:
            self.keys(["Return"])
        result = f'set {role_of(node)} "{name_of(node)}" to {text[:80]!r}'
        return result + ("\n" + self.observe(wid) if observe else "")

    FIELD_ROLES = EDITABLE | {"check box", "toggle button", "radio button", "switch",
                              "combo box", "slider", "spin button", "toggle"}

    def field_for(self, label, items):
        """The form field a label names: a field whose own name matches
        (exact first), else the first field after a text that matches."""
        wanted = " ".join(str(label).lower().split())
        fields = [(i, it) for i, it in enumerate(items) if it[1] in self.FIELD_ROLES]
        for exact in (True, False):
            for _i, it in fields:
                name = " ".join(it[2].lower().split())
                if name and (name == wanted if exact else wanted in name):
                    return it[4]
        for i, it in enumerate(items):
            if it[1] not in self.FIELD_ROLES and wanted in it[2].lower():
                for later in items[i + 1:i + 6]:
                    if later[1] in self.FIELD_ROLES:
                        return later[4]
        return None

    def do_fill(self, fields, press=None, submit=False, window=None, observe=True):
        """Fill a form in one call. fields: {"label": value} — text for text
        fields, true/false for check boxes and switches, an option's name for
        drop-downs. press: a button to click afterwards ("Sign in", "Save");
        submit=true presses Enter instead. Works in web pages and apps alike."""
        if not isinstance(fields, dict) or not fields:
            raise AgentError('fields is an object like {"Email": "a@b.c", "Remember me": true}')
        zen_window = self.find_zen_window(window)
        root = self.accessible_window(zen_window)
        items = self.walk(root, everything=True)
        done, missing = [], []
        for label, value in fields.items():
            node = self.field_for(label, items)
            if node is None:
                missing.append(label)
                continue
            ref = self.ref_for(node)
            role = role_of(node)
            if isinstance(value, bool) or role in ("check box", "toggle button", "switch", "toggle", "radio button"):
                on = value if isinstance(value, bool) else str(value).lower() in ("1", "true", "on", "yes")
                done.append(self.do_toggle(ref, on=on, observe=False))
            elif role == "combo box":
                self.activate(node)
                self.settle(0.2, 0.6)
                option = self.find_control(str(value), prefer_menus=True)
                if option is None:
                    self.keys(["Escape"])
                    missing.append(f"{label} (no option {value!r})")
                    continue
                self.activate(option)
                done.append(f'chose {value!r} in "{name_of(node) or label}"')
            elif role in ("slider", "spin button") and not isinstance(value, str):
                done.append(self.do_set_value(ref, value))
            else:
                done.append(self.do_set_text(ref, str(value), observe=False))
        if missing:
            done.append("not found: " + ", ".join(map(str, missing))
                        + " (snapshot to see the field names)")
        if press:
            done.append(self.do_click(str(press), observe=False).splitlines()[0])
        elif submit:
            self.keys(["Return"])
            done.append("pressed Return")
        result = "\n".join(done)
        return result + ("\n" + self.observe(zen_window["id"]) if observe else "")

    def do_focus(self, ref=None, window=None):
        """Move the keyboard focus to an element (ref), or bring a window to
        the front and focus it (window)."""
        if ref is None:
            if window is None:
                raise AgentError("give ref (an element) or window")
            w = self.find_zen_window(window)
            self.zen(f"show {w['id']}", settle=0.1)  # moved only if out of sight
            return f"focused {window_line(w)}"
        node = self.node(ref)
        component = _safe(node.get_component_iface)
        if component is None or not _safe(component.grab_focus, False):
            raise AgentError(f'{role_of(node)} "{name_of(node)}" can\'t take focus')
        return f'focused {role_of(node)} "{name_of(node)}"'

    def do_toggle(self, ref, on=None, observe=True):
        """Set a check box / switch / toggle to on or off (on=true/false), or
        flip it (no on). Does nothing if it is already right."""
        node = self.node(ref)
        states = states_of(node)
        now = has(states, Atspi.StateType.CHECKED) or has(states, Atspi.StateType.PRESSED)
        if on is not None and bool(on) == now:
            return f'{name_of(node)!r} is already {"on" if now else "off"}'
        if not self.activate(node):
            raise AgentError(f'{name_of(node)!r} can\'t be toggled')
        time.sleep(0.05)
        after = states_of(node)
        now = has(after, Atspi.StateType.CHECKED) or has(after, Atspi.StateType.PRESSED)
        result = f'{name_of(node)!r} is now {"on" if now else "off"}'
        return result + ("\n" + self.observe(self.window_of_node(node)) if observe else "")

    def do_set_value(self, ref, value):
        """Set a slider or spin button to a number."""
        node = self.node(ref)
        iface = _safe(node.get_value_iface)
        if iface is None or not _safe(lambda: iface.set_current_value(float(value)), False):
            raise AgentError(f'{name_of(node)!r} has no settable value')
        return f'{name_of(node)!r} = {value_of(node)}'

    def do_select(self, ref, observe=True):
        """Select a list row, tab or option (without opening it)."""
        node = self.node(ref)
        parent = _safe(node.get_parent)
        selection = _safe(parent.get_selection_iface) if parent else None
        index = _safe(node.get_index_in_parent)
        if selection is not None and index is not None and \
                _safe(lambda: selection.select_child(index), False):
            result = f'selected {name_of(node)!r}'
        elif self.activate(node):
            result = f'activated {name_of(node)!r}'
        else:
            raise AgentError(f'{name_of(node)!r} can\'t be selected')
        return result + ("\n" + self.observe(self.window_of_node(node)) if observe else "")

    def do_scroll_to(self, ref):
        """Scroll so an element is on screen."""
        node = self.node(ref)
        component = _safe(node.get_component_iface)
        if component is None or not _safe(
                lambda: component.scroll_to(Atspi.ScrollType.ANYWHERE), False):
            raise AgentError(f'{name_of(node)!r} can\'t be scrolled to')
        return f'scrolled to {name_of(node)!r}'

    def do_menu(self, path, window=None, observe=True):
        """Pick a menu entry by its path, e.g. "File > Save As" or
        "Main Menu > Preferences": each step is clicked, then the next is
        looked for (menus open as they are clicked)."""
        steps = [s.strip() for s in str(path).replace("→", ">").split(">") if s.strip()]
        zen_window = self.find_zen_window(window)
        for n, step in enumerate(steps):
            node = None
            deadline = time.time() + 2.0
            while node is None and time.time() < deadline:
                node = self.find_control(step, prefer_menus=True)
                if node is None:
                    time.sleep(0.1)
            if node is None:
                raise AgentError(f"menu step {step!r} not found"
                                 + (f" after {' > '.join(steps[:n])}" if n else ""))
            if not self.activate(node):
                raise AgentError(f"menu step {step!r} can't be clicked")
            time.sleep(0.15)
        return f"picked {' > '.join(steps)}" + (
            "\n" + self.observe(zen_window["id"]) if observe else "")

    def find_control(self, name, prefer_menus=False):
        """A visible control called `name` in any open window, menus first."""
        wanted = name.lower()
        best = None
        for zen_window in [self.current_window()] + self.zen_windows():
            if zen_window is None:
                continue
            root = _safe(lambda zw=zen_window: self.accessible_window(zw))
            if root is None:
                continue
            for kind, role, n, value, node, states in self.walk(root):
                if kind == "text":
                    continue
                score = None
                if n.lower() == wanted:
                    score = 0
                elif n.lower().startswith(wanted) or squash(n) == squash(name):
                    score = 1
                elif wanted in n.lower():
                    score = 2
                if score is None:
                    continue
                if prefer_menus and "menu" in role:
                    score -= 0.5
                if best is None or score < best[0]:
                    best = (score, node)
            if best is not None and best[0] <= 0:
                break
        if best is None:
            return None
        self.ref_for(best[1])
        return best[1]

    # ---- keyboard

    def x11_display(self):
        """DISPLAY of Zen's Xwayland if the window with the keyboard is an X11
        app, else None. X apps get keys the X way (xdotool): zen-type's
        made-up keymaps reach Xwayland too late and come out as wrong keys."""
        focused = next((w for w in self.zen_windows() if w.get("focused")), None)
        if not focused or not focused.get("x11"):
            return None
        display = os.environ.get("DISPLAY")
        if not display:
            try:
                with open(os.path.join(RUNTIME_DIR, "zen-session.env")) as f:
                    for line in f:
                        if line.startswith("DISPLAY="):
                            display = line.split("=", 1)[1].strip()
            except OSError:
                pass
        return display or None

    def xdotool(self, display, args, input_text=None):
        env = dict(os.environ, DISPLAY=display)
        time.sleep(0.12)  # X focus follows Wayland's a moment later: keys sent
        # right after a focus change would lose the first one
        try:
            result = subprocess.run(["xdotool"] + args, input=input_text, text=True,
                                    capture_output=True, timeout=60, env=env)
        except (OSError, subprocess.SubprocessError) as error:
            raise AgentError(f"typing into the X11 app failed ({error})") from error
        if result.returncode:
            raise AgentError(result.stderr.strip() or "typing into the X11 app failed")

    def keys(self, combos):
        # desktop shortcuts (Super+..., Alt+Tab) are Zen's: they go through
        # its keyboard even when an X11 app has focus
        desktop = any("super" in c.lower() or "logo" in c.lower() or
                      c.lower().replace(" ", "") in ("alt+tab", "alt+shift+tab")
                      for c in combos)
        display = None if desktop else self.x11_display()
        if display:
            self.xdotool(display, ["key", "--clearmodifiers", "--delay", "12"] + list(combos))
            return
        args = [ZEN_TYPE]
        for combo in combos:
            if "+" in combo and len(combo) > 1:
                args += ["--combo", combo]
            else:
                args += ["--key", combo]
        code, _out, err = run(args)
        if code:
            raise AgentError(err.strip() or "key press failed")

    agent_urls = []  # pages the agent opened (it may reuse those tabs)

    def paste_text(self, text):
        """Put text where the keyboard is, through the clipboard (exact, and
        instant even for long text); the clipboard is put back after."""
        _code, before, _err = run(["wl-paste", "--no-newline"], timeout=3)
        copy = subprocess.Popen(["wl-copy"], stdin=subprocess.PIPE, text=True,
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        copy.communicate(text, timeout=3)
        time.sleep(0.08)
        self.keys(["ctrl+v"])
        time.sleep(0.15)
        if before:
            restore = subprocess.Popen(["wl-copy"], stdin=subprocess.PIPE, text=True,
                                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            restore.communicate(before, timeout=3)

    def show_window(self, wid):
        """Bring a window the agent worked in where the user can see it
        (a window the user pinned stays put)."""
        try:
            window = self.find_zen_window(wid)
            if not window.get("locked"):
                # moved only if out of sight (not out of the grid, not pinned)
                self.zen(f"show {wid}", settle=0.1)
        except AgentError:
            pass

    TERMINALS = ("kitty", "foot", "alacritty", "terminal", "console", "xterm", "konsole", "wezterm")

    def type_text(self, text):
        # Characters above U+FFFF (most emoji) can't be typed into Chrome and
        # other apps that read key events 16 bits at a time; those texts go
        # in through the clipboard instead (put back after). Terminals paste
        # differently and take them as keys fine.
        if any(ord(c) > 0xFFFF for c in text):
            window = self.current_window() or {}
            app = (window.get("app_id") or "").lower()
            try:  # the program, too: a terminal may be given any app id
                with open(f"/proc/{int(window.get('pid') or 0)}/comm") as f:
                    app += " " + f.read().strip().lower()
            except (OSError, ValueError):
                pass
            if not any(t in app for t in self.TERMINALS):
                self.paste_text(text)
                return
        display = self.x11_display()
        if display:
            self.xdotool(display, ["type", "--clearmodifiers", "--delay", "6", "--file", "-"],
                         input_text=text)
            return
        code, _out, err = run([ZEN_TYPE], input_text=text, timeout=60)
        if code:
            raise AgentError(err.strip() or "typing failed")

    def do_key(self, keys, window=None, observe=True):
        """Press keys or shortcuts in the focused window (or `window`, after
        focusing it): "Return", "ctrl+s", ["ctrl+l", "Tab"], "alt+F4"; names
        are xkb key names (Return, Escape, Tab, BackSpace, Delete, Up,
        Page_Down, F5...)."""
        if window is not None:
            self.do_focus(window=window)
        if isinstance(keys, str):
            keys = keys.split() if " " in keys.strip() else [keys]
        before = self.current_window()
        self.keys(keys)
        result = f"pressed {' '.join(keys)}"
        return result + ("\n" + self.observe(before["id"] if before else None) if observe else "")

    def do_type(self, text, window=None, observe=False):
        """Type text into whatever has keyboard focus (any app, terminals
        too), or into `window` after focusing it. Use set_text for fields:
        it is faster."""
        if window is not None:
            self.do_focus(window=window)
        self.type_text(text)
        return f"typed {len(text)} characters" + ("\n" + self.observe() if observe else "")

    # ---- windows (through Zen)

    def zen(self, line, settle=0.35):
        try:
            fd = os.open(CONTROL_FIFO, os.O_WRONLY | os.O_NONBLOCK)
        except OSError as error:
            raise AgentError(f"Zen isn't running ({error})") from error
        words = line.split()
        if words[:1] == ["click"] and len(words) >= 4:
            line += f"\nmark {words[1]} {words[2]} {words[3]}"  # show where (a ring)
        try:
            os.write(fd, (line + "\n").encode())
        finally:
            os.close(fd)
        time.sleep(settle)  # Zen republishes the window list every 300 ms

    def spot(self, w, shell):
        """(angle in degrees right of where the user faces, distance in m,
        half-width in degrees) of a window, as seen from the user's head."""
        hx, _hy, hz = shell.get("head", [0, 1.2, 0])
        fx, _fy, fz = shell.get("forward", [0, 0, -1])
        cx, _cy, cz = w.get("center", [0, 0, -1.2])
        dx, dz = cx - hx, cz - hz
        distance = max(math.hypot(dx, dz), 0.05)
        angle = math.degrees(math.atan2(dx, -dz) - math.atan2(fx, -fz))
        angle = (angle + 180) % 360 - 180
        ppm = max(w.get("pixel_per_meter") or 1100, 1)
        width, height = w["width"] / ppm, w["height"] / ppm
        return angle, distance, math.degrees(width / 2 / distance), \
            w.get("center", [0, 1.2, 0])[1], height

    def clear_distance(self, w, angle, distance, up=0):
        """A distance at which `w`, placed at `angle`, cuts through no other
        window: 0.2 m in front of any it overlaps at nearly the same depth,
        or behind it when that would come too close to the user."""
        try:
            shell = json.load(open(os.path.join(RUNTIME_DIR, "zen-shell.json")))
        except (OSError, ValueError):
            return distance
        ppm = max(w.get("pixel_per_meter") or 1100, 1)
        width, height = w["width"] / ppm, w["height"] / ppm
        middle = shell.get("head", [0, 1.2, 0])[1] + float(up or 0)
        others = [self.spot(o, shell) for o in self.zen_windows()
                  if o["id"] != w["id"] and o.get("kind", "app") == "app"]

        def free(d):
            half = math.degrees(width / 2 / d)
            return all(abs(a - angle) >= half + h
                       or abs(y - middle) >= (height + oh) / 2
                       or abs(od - d) >= 0.15
                       for a, od, h, y, oh in others)

        # the free depth nearest the one asked for, from 0.6 m to 3 m
        candidates = sorted((round(0.6 + 0.05 * n, 2) for n in range(49)),
                            key=lambda d: abs(d - distance))
        if free(distance):
            return round(distance, 2)
        return next((d for d in candidates if free(d)), round(distance, 2))

    def do_window(self, action, window=None, width=None, height=None,
                  angle=None, up=None, distance=None, factor=None, exact=False):
        """Manage a window: action = focus | front (bring in front of the user)
        | close | resize (width, height in pixels) | zoom (factor: 1.25 =
        bigger in space, same pixels) | place (angle: degrees right of where
        the user faces, negative = left; up: meters above eye level;
        distance: meters, ~1.2 normal; moved forward or back a little if it
        would cut through another window, unless exact=true) | lock | unlock
        | fullscreen | unfullscreen (theatre: a big curved screen a couple of
        meters out, the other windows stepping back behind it; for videos,
        slides, games). A locked window (the user pinned it with its padlock) never moves:
        place and front leave it where it is."""
        w = self.find_zen_window(window)
        wid = w["id"]
        open_before = {x["id"] for x in self.zen_windows()}
        if action in ("lock", "unlock"):
            self.zen(f"lock {wid} {1 if action == 'lock' else 0}")
            return window_line(self.find_zen_window(wid))
        if action in ("fullscreen", "unfullscreen", "theatre"):
            self.zen(f"fullscreen {wid} {0 if action == 'unfullscreen' else 1}", settle=0.6)
            return window_line(self.find_zen_window(wid))
        if action in ("place", "front") and w.get("locked"):
            raise AgentError(f"{app_label(w)} is locked where it is (the user pinned it); "
                             f"it can't be moved unless it is unlocked (window action=unlock)")
        if action in ("focus", "front", "close"):
            self.zen(f"{action} {wid}")
        elif action == "resize":
            self.zen(f"resize {wid} {int(width or w['width'])} {int(height or w['height'])}")
        elif action == "zoom":
            self.zen(f"zoom {wid} {float(factor or 1.25)}")
        elif action == "place":
            distance = float(distance or 1.2)
            if not exact:
                distance = self.clear_distance(w, float(angle or 0), distance, up)
            self.zen(f"place {wid} {float(angle or 0)} {float(up or 0)} {distance}")
        else:
            raise AgentError("action is one of focus, front, close, resize, zoom, place, lock, unlock, fullscreen, unfullscreen")
        if action == "close":
            before = open_before
            deadline = time.time() + 1.5
            while time.time() < deadline:
                if all(x["id"] != wid for x in self.zen_windows()):
                    return f"closed {w.get('app_id')}"
                time.sleep(0.1)
            # still there: it is probably asking something (unsaved changes)
            dialogs = [x for x in self.zen_windows() if x["id"] not in before]
            if dialogs:
                return (f"{app_label(w)} didn't close; it opened a dialog:\n"
                        + self.do_snapshot(window=dialogs[0]["id"], max_lines=20))
            # a prompt inside the window (libadwaita apps): show its buttons
            try:
                text, table = self.render(w, self.accessible_window(w), max_lines=400)
                prompt = [line for line in table.values()
                          if re.search(r'button "(Discard|Don.t Save|Close Without Saving|Save|'
                                       r'Save As.*|Cancel|Quit|Close Anyway)"', line)]
                if len(prompt) >= 2:
                    return (f"{app_label(w)} didn't close: it's asking first (unsaved work?).\n"
                            + "\n".join(prompt) + "\nAsk the user which they want.")
            except AgentError:
                pass
            return (f"{app_label(w)} didn't close (it may be asking about unsaved work, or "
                    f"refused); look at it with snapshot window={wid}")
        return window_line(self.find_zen_window(wid))

    def remember_layout(self, what):
        poses = {w["id"]: (list(w.get("center") or []), w["width"], w["height"],
                           w.get("pixel_per_meter") or 0)
                 for w in self.zen_windows() if w.get("kind", "app") == "app" and w.get("placed", True)}
        tiling = read_json(SHELL_FILE, {}).get("tiling", False)
        self.layout_history.append((what, poses, tiling))
        del self.layout_history[:-20]

    def do_undo(self):
        """Put windows back where they were before the last window or arrange
        call (place, resize, zoom, front, tile...). Repeat to go further back."""
        if not self.layout_history:
            return "nothing to undo"
        what, poses, tiling = self.layout_history.pop()
        if read_json(SHELL_FILE, {}).get("tiling", False) != tiling:
            self.zen(f"tile {'on keep' if tiling else 'off'}")
        restored = 0
        for w in self.zen_windows():
            pose = poses.get(w["id"])
            if pose is not None:
                self.apply_pose(w, pose)
                restored += 1
        return f"undid {what}: {restored} windows back where they were"

    def apply_pose(self, w, pose):
        """Put a window at a saved (center, width, height, pixel_per_meter)."""
        center, width, height, ppm = pose
        if (w["width"], w["height"]) != (width, height):
            self.zen(f"resize {w['id']} {width} {height}", settle=0.05)
        now_ppm = w.get("pixel_per_meter") or 0
        if ppm and now_ppm and abs(now_ppm - ppm) > 1:
            self.zen(f"zoom {w['id']} {now_ppm / ppm:.4f}", settle=0.05)
        if w.get("locked"):
            return  # pinned by the user
        if len(center) == 3 and any(abs(a - b) > 0.005 for a, b in zip(center, w.get("center") or [])):
            self.zen(f"move {w['id']} {center[0]:.4f} {center[1]:.4f} {center[2]:.4f}", settle=0.05)

    def do_layout(self, action="list", name=None, launch=False):
        """Named layouts: action = save (where every window is now, under
        `name`) | restore (put windows back; launch=true also opens apps that
        are missing) | list | delete. Windows are matched by app and title."""
        layouts = read_json(LAYOUTS_FILE, {})
        if action == "list":
            if not layouts:
                return "no saved layouts"
            return "\n".join(f"{n}: " + ", ".join(sorted({app_label({'app_id': e['app_id']}) for e in entries}))
                             for n, entries in layouts.items())
        if not name:
            raise AgentError("give the layout a name")
        name = str(name)
        if action == "save":
            entries = [{"app_id": w.get("app_id") or "", "title": w.get("title") or "",
                        "pose": [list(w.get("center") or []), w["width"], w["height"],
                                 w.get("pixel_per_meter") or 0]}
                       for w in self.zen_windows()
                       if w.get("kind", "app") == "app" and w.get("center")]
            layouts[name] = entries
            write_json(LAYOUTS_FILE, layouts)
            return f"saved layout {name!r} with {len(entries)} windows"
        if action == "delete":
            if layouts.pop(name, None) is None:
                raise AgentError(f"no layout {name!r}")
            write_json(LAYOUTS_FILE, layouts)
            return f"deleted layout {name!r}"
        if action != "restore":
            raise AgentError("action is save, restore, list or delete")
        entries = layouts.get(name)
        if entries is None:
            raise AgentError(f"no layout {name!r}; saved: {', '.join(layouts) or 'none'}")
        self.remember_layout(f"layout restore {name}")
        if read_json(SHELL_FILE, {}).get("tiling", False):
            self.zen("tile off")
        used, placed, missing = set(), 0, []
        for entry in entries:
            def candidates():
                return [w for w in self.zen_windows() if w["id"] not in used
                        and w.get("app_id") == entry["app_id"] and w.get("kind", "app") == "app"]
            found = candidates()
            if not found and launch and entry["app_id"]:
                try:
                    self.do_launch(entry["app_id"], observe=False)
                except AgentError:
                    pass
                found = candidates()
            if not found:
                missing.append(app_label({"app_id": entry["app_id"]}))
                continue
            w = next((c for c in found if c.get("title") == entry["title"]), found[0])
            used.add(w["id"])
            self.apply_pose(w, entry["pose"])
            placed += 1
        return (f"restored layout {name!r}: {placed} windows placed"
                + (f"; not open: {', '.join(missing)} (launch=true opens them)" if missing else ""))

    def do_arrange(self, layout="tile", windows=None, _distance=None, _clear=True):
        """Arrange windows: layout = tile (auto-arrange on: windows share a
        wall in front of the user; windows the user took out of it stay out,
        unless named in windows, which go back in) | free (auto-arrange off) |
        row (side by side on an arc, given windows or all; with auto-arrange
        on, just those leave the grid) | stack (one in front) |
        overview (every window shrinks into a grid in front of the user to
        pick one from, like Alt+Tab; temporary: picking one, Escape or
        overview_off puts them all back)."""
        if layout in ("overview", "overview_off"):
            self.zen("overview " + ("off" if layout == "overview_off" else "on"), settle=0.4)
            return ("overview closed: windows back where they were" if layout == "overview_off"
                    else "overview open: the user can point at a window and click it "
                         "(or Enter) to pick it; Escape closes it")
        if layout == "tile":
            for x in windows or []:  # named: back into the grid
                self.zen(f"untile {self.find_zen_window(x)['id']} 0", settle=0)
            self.zen("tile on keep")
        elif layout == "free":
            self.zen("tile off")
        elif layout in ("row", "stack"):
            tiling = read_json(SHELL_FILE, {}).get("tiling", False)
            if not windows or not tiling:
                self.zen("tile off", settle=0)  # all of them: the grid goes
                tiling = False
            chosen = [self.find_zen_window(x) for x in windows] if windows else \
                [w for w in self.zen_windows() if w.get("kind", "app") == "app"]
            chosen = [w for w in chosen if not w.get("locked")]  # pinned: stay
            if tiling:  # only these leave the grid; the rest stay in it
                for w in chosen:
                    self.zen(f"untile {w['id']}", settle=0)
            if layout == "row":
                total = sum(w["width"] / max(w.get("pixel_per_meter") or 1100, 1)
                            for w in chosen) + 0.05 * (len(chosen) - 1)
                # keep the row within about ±50° (farther back when it's long)
                distance = _distance or max(1.2, total / math.radians(100))
                x = -total / 2
                for w in chosen:
                    width = w["width"] / max(w.get("pixel_per_meter") or 1100, 1)
                    mid = x + width / 2
                    angle = mid / distance * 180 / math.pi
                    up = self.up_below_bar(w, distance)
                    self.zen(f"place {w['id']} {angle:.1f} {up:.2f} {distance:.2f}", settle=0)
                    x += width + 0.05
                # the other windows step back behind the row, where they were
                # in direction, so none sits in front of it or cuts into it
                shell = read_json(SHELL_FILE, {})
                head = shell.get("head") or [0, 1.2, 0]
                fx, _fy, fz = shell.get("forward") or [0, 0, -1]
                facing = math.degrees(math.atan2(fx, -fz))  # place's angles start here
                ids = {w["id"] for w in chosen}
                ahead = []
                for w in self.zen_windows() if _clear else []:
                    if w["id"] in ids or w.get("kind", "app") != "app" or not w.get("center") \
                            or is_agent_panel(w.get("app_id")) or w.get("tiled") \
                            or w.get("locked"):
                        continue  # the grid and pinned windows keep their places
                    dx, dy, dz = (w["center"][i] - head[i] for i in range(3))
                    reach = math.hypot(dx, dz)
                    if reach < distance + 0.4:  # in front of the row or cutting into it
                        ahead.append((reach, w, dx, dy, dz))
                # each a step farther than the last, in their order: two at one
                # depth would flicker where they overlap
                for k, (reach, w, dx, dy, dz) in enumerate(sorted(ahead, key=lambda a: a[0])):
                    yaw = (math.degrees(math.atan2(dx, -dz)) - facing + 180) % 360 - 180
                    back = distance + 0.6 + 0.15 * k
                    up = dy * back / (reach or 1.0)  # same direction, farther
                    self.zen(f"place {w['id']} {yaw:.1f} {up:.2f} {back:.2f}", settle=0)
            else:
                for n, w in enumerate(chosen):
                    d = 1.2 + 0.05 * n
                    self.zen(f"place {w['id']} 0 {self.up_below_bar(w, d):.2f} {d}", settle=0)
        else:
            raise AgentError("layout is tile, free, row or stack")
        if layout in ("row", "stack"):
            time.sleep(0.35)  # once, for the window list to catch up
            names = ", ".join(app_label(w) for w in chosen)
            done = (f"placed side by side, left to right: {names}" if layout == "row"
                    else f"stacked, front to back: {names}")
            return done + " (done; no need to check)"
        return ("auto-arrange on: windows now share a wall in front of you" if layout == "tile"
                else "auto-arrange off: windows stay where they are put")

    def pitch_below_bar(self, w, distance):
        """The pitch (degrees, 0 = eye level) for a window clear of the bar as
        you see it: with the bar low, as low as it can go with its bottom edge
        above the bar; with the bar high, as high as it can go under it."""
        head = read_json(SHELL_FILE, {}).get("head") or [0, 1.2, 0]
        bar = next((x for x in self.zen_windows(include_shell=True)
                    if x.get("app_id") == "dev.atrium.Bar"), None)
        if not bar or not bar.get("center") or not bar.get("pixel_per_meter"):
            return 0.0
        bx, by, bz = bar["center"]
        bar_half = bar["height"] / bar["pixel_per_meter"] / 2
        bar_reach = math.hypot(bx - head[0], bz - head[2]) or 1.0
        half = w["height"] / max(w.get("pixel_per_meter") or 1100, 1) / 2
        if by < head[1]:
            # the bar below eye level (where it lives now): the window's
            # bottom edge, controls and all, stays above the bar's top
            limit = math.atan2(by + bar_half - head[1], bar_reach) + math.radians(2.5)
            pitch = math.atan((distance * math.tan(limit) + half + 0.045) / distance)
            return math.degrees(max(pitch, math.radians(-8)))
        limit = math.atan2(by - bar_half - head[1], bar_reach) - math.radians(2.5)
        # top edge at distance d: d*tan(pitch) + half must stay under d*tan(limit)
        pitch = math.atan((distance * math.tan(limit) - half) / distance)
        return min(0.0, math.degrees(pitch))

    def up_below_bar(self, w, distance):
        """Like pitch_below_bar, in what Zen's place takes: meters above eye
        level at that distance."""
        return distance * math.tan(math.radians(self.pitch_below_bar(w, distance)))

    # ---- events

    def watch_windows(self):
        """Background: turn changes in Zen's window list into events
        (opened, closed, focused, retitled) and notifications. Reads files;
        no AT-SPI."""
        before = None
        seen_note = max([n.get("ts", 0) for n in read_json(NOTIFICATIONS_FILE, [])] or [0])
        while True:
            try:
                now = {w["id"]: w for w in self.zen_windows()}
            except Exception:
                now = before or {}
            found = []
            for note in read_json(NOTIFICATIONS_FILE, []):
                if note.get("ts", 0) > seen_note:
                    seen_note = note["ts"]
                    body = f' — {note["body"]}' if note.get("body") else ""
                    found.append(f'notification from {note.get("app") or "an app"}: '
                                 f'{note.get("summary", "")}{body}'[:300])
            if before is not None:
                for wid, w in now.items():
                    label = f'{app_label(w)} "{(w.get("title") or "")[:60]}" (window {wid})'
                    old = before.get(wid)
                    if old is None:
                        found.append(f"opened {label}")
                    else:
                        if w.get("title") != old.get("title"):
                            found.append(f'title of {app_label(w)} (window {wid}) is now "{(w.get("title") or "")[:80]}"')
                        if w.get("focused") and not old.get("focused"):
                            found.append(f"focused {label}")
                for wid, old in before.items():
                    if wid not in now:
                        found.append(f'closed {app_label(old)} "{(old.get("title") or "")[:60]}" (window {wid})')
            if found:
                with self.event_cond:
                    for text in found:
                        self.event_seq += 1
                        self.event_log.append((self.event_seq, time.time(), text))
                    del self.event_log[:-500]
                    self.event_cond.notify_all()
            before = now
            time.sleep(0.2)

    def do_events(self, since=None, wait=10, match=None):
        """What happened (windows opened, closed, focused, retitled; desktop
        notifications) after event number `since` (leave out: from now on). Waits up to
        `wait` seconds for the first one (or one containing `match`), so it
        replaces polling: e.g. wait for a download, a page title, a dialog.
        Returns the events and the number to pass as `since` next time."""
        deadline = time.time() + float(wait)
        with self.event_cond:
            start = self.event_seq if since is None else int(since)
            while True:
                found = [(n, t, text) for n, t, text in self.event_log if n > start
                         and (not match or str(match).lower() in text.lower())]
                left = deadline - time.time()
                if found or left <= 0:
                    break
                self.event_cond.wait(min(left, 0.5))
            last = self.event_seq
        lines = [f"{n}. {time.strftime('%H:%M:%S', time.localtime(t))} {text}" for n, t, text in found]
        return ("\n".join(lines) if lines else f"nothing happened in {wait} s") + f"\nsince={last}"

    # ---- browser

    BROWSERS = ("chrome", "chromium", "brave", "firefox", "vivaldi", "edge")
    LAUNCH_BINARIES = {"chrome": "google-chrome", "google chrome": "google-chrome",
                       "google-chrome": "google-chrome", "chromium": "chromium",
                       "firefox": "firefox", "files": "nautilus", "terminal": "kitty"}

    def nodes(self, root, roles, limit=4000, showing=True):
        """Elements under `root` whose role is one of `roles`, in order."""
        out, stack, seen = [], [root], 0
        while stack and seen < limit:
            node = stack.pop()
            seen += 1
            if showing and node is not root:
                states = states_of(node)
                if states is not None and not has(states, Atspi.StateType.SHOWING):
                    continue
            if role_of(node) in roles:
                out.append(node)
            count = _safe(node.get_child_count, 0)
            for k in reversed(range(min(count, 500))):
                child = _safe(lambda k=k: node.get_child_at_index(k))
                if child is not None:
                    stack.append(child)
        return out

    def pick_browser(self, allow_pinned=True):
        """The user's browser window to use: the focused one, else the one
        used last. A window the user pinned (locked) is theirs to keep where
        it is and may be out of sight, so it is used only when there is no
        other (and never when allow_pinned is false)."""
        found = [w for w in self.zen_windows()
                 if any(b in (w.get("app_id") or "").lower() for b in self.BROWSERS)
                 and not is_automated(w)]  # never a bot's own browser
        free = [w for w in found if not w.get("locked")]
        pool = free or (found if allow_pinned else [])
        if not pool:
            return None
        pool.sort(key=lambda w: (bool(w.get("focused")), w.get("focused_at", 0)), reverse=True)
        return pool[0]["id"]

    def open_browser_window(self, url):
        """A new browser window in front of the user, showing url."""
        before = {w["id"] for w in self.zen_windows()}
        browser = next((b for b in ("google-chrome", "chromium", "brave-browser", "firefox")
                        if shutil.which(b)), "google-chrome")
        subprocess.Popen([browser, "--new-window", str(url)], stdout=subprocess.DEVNULL,
                         stderr=subprocess.DEVNULL, start_new_session=True)
        deadline = time.time() + 10
        while time.time() < deadline:
            new = [w for w in self.zen_windows() if w["id"] not in before
                   and any(b in (w.get("app_id") or "").lower() for b in self.BROWSERS)]
            if new:
                wid = new[0]["id"]
                self.zen(f"show {wid}", settle=0.2)
                self.wait_page(wid, None, None, timeout=10)
                return wid
            time.sleep(0.15)
        raise AgentError("Chrome didn't open a window")

    def browser_parts(self, window=None):
        """(zen window, accessible root, address bar, page document, tabs)."""
        if window is None:
            window = self.pick_browser()
            if window is None:
                raise AgentError("no browser window of the user's open (launch chrome first)")
        zen_window = self.find_zen_window(window)
        root = self.accessible_window(zen_window)
        entries = self.nodes(root, ("entry", "text", "combo box"), limit=3000)
        address = next((n for n in entries if any(
            k in name_of(n).lower() for k in ("address", "search or enter", "location"))), None)
        docs = self.nodes(root, ("document web", "document frame"), limit=3000)
        # every tab has a document: the one on screen is the one showing
        showing = [d for d in docs if has(states_of(d), Atspi.StateType.SHOWING)]
        doc = (showing or docs or [None])[0]
        tabs = self.nodes(root, ("page tab",), limit=3000)
        return zen_window, root, address, doc, tabs

    BLOCK_ROLES = {"paragraph", "heading", "list item", "section", "article",
                   "table row", "block quote", "form", "list", "table", "landmark",
                   "header", "footer", "caption", "description list", "separator"}

    def page_text(self, doc, max_chars=8000):
        """A page's text in reading order: links kept inside their sentences,
        headings marked with #, one block per line."""
        budget = [0]

        def flat(node, depth):
            if depth > 60 or budget[0] > max_chars * 2:
                return ""
            states = states_of(node)
            if depth and states is not None and not has(states, Atspi.StateType.SHOWING):
                return ""
            role = role_of(node)
            count = min(_safe(node.get_child_count, 0), 800)
            kids = [_safe(lambda k=k: node.get_child_at_index(k)) for k in range(count)]
            kids = [k for k in kids if k is not None]
            text = text_of(node, 20000) if _safe(node.get_text_iface) is not None else ""
            if text and "\ufffc" in text:
                hyper = _safe(node.get_hypertext_iface) is not None
                parts = text.split("\ufffc")
                out, offset = parts[0], len(parts[0])
                for i, part in enumerate(parts[1:]):
                    child = None
                    if hyper:
                        def embedded(offset=offset):
                            index = Atspi.Hypertext.get_link_index(node, offset)
                            return Atspi.Hypertext.get_link(node, index).get_object(0)
                        child = _safe(embedded)
                    if child is None and i < len(kids):
                        child = kids[i]
                    out += (flat(child, depth + 1) if child is not None else "") + part
                    offset += 1 + len(part)
            elif text:
                out = text
            else:
                out = "".join(flat(k, depth + 1) for k in kids)
            if role == "image" and not out.strip():
                out = f"[image: {name_of(node)}]" if name_of(node) else ""
            budget[0] += len(text)
            if role == "heading":
                level = _safe(lambda: node.get_attributes().get("level"), "") or ""
                out = "\n" + "#" * max(1, min(int(level) if str(level).isdigit() else 2, 6)) + " " + out.strip() + "\n"
            elif role in self.BLOCK_ROLES:
                out = "\n" + out + "\n"
            return out

        lines, seen = [], set()
        for line in flat(doc, 0).split("\n"):
            line = " ".join(line.split())
            if not line or (lines and lines[-1] == line):
                continue
            lines.append(line)
        return "\n".join(lines)[:max_chars]

    def browser_state(self, window=None, text_chars=0):
        zen_window, root, address, doc, tabs = self.browser_parts(window)
        url = text_of(address, 2000) if address is not None else "?"
        lines = [window_line(zen_window), f"url: {url}",
                 f"page: {name_of(doc) if doc is not None else '(none)'}"]
        if tabs:
            lines.append("tabs: " + " | ".join(
                f"{self.ref_for(t)} {name_of(t)}" + (" [current]" if has(states_of(t), Atspi.StateType.SELECTED) else "")
                for t in tabs[:30]))
        if text_chars and doc is not None:
            lines.append("---")
            lines.append(self.page_text(doc, text_chars))
        return "\n".join(lines)

    def wait_page(self, window, old_url=None, old_title=None, timeout=15):
        """Wait until the page has changed and stopped loading."""
        deadline = time.time() + timeout
        changed_at = None
        while time.time() < deadline:
            self.settle(0.1, 0.3, 0.08)
            try:
                _w, _r, address, doc, _t = self.browser_parts(window)
            except AgentError:
                continue
            url = text_of(address, 2000) if address is not None else None
            title = name_of(doc) if doc is not None else None
            busy = doc is not None and has(states_of(doc), Atspi.StateType.BUSY)
            # the address bar changes at once; the new page has a title and
            # content only once it has really loaded
            ready = bool(title) and _safe(doc.get_child_count, 0) > 0 if doc is not None else False
            if (url, title) != (old_url, old_title) or (old_url is None and old_title is None):
                changed_at = changed_at or time.time()
                if not busy and ready and time.time() - changed_at > 0.3:
                    return True
        return False

    def do_browser(self, action="state", url=None, tab=None, query=None,
                   window=None, max_chars=8000, limit=40):
        """Drive a web browser (Chrome/Chromium/Firefox) in one call:
        action = state (url, page title, tabs) | go (open `url` in this tab;
        waits for it to load, returns the start of the page text) | text
        (page text, up to max_chars) | links (links with refs and addresses,
        filtered by `query`) | tab (switch to tab by ref, number or title) |
        new (new tab, opens `url` if given) | close (this tab) | back |
        forward | reload."""
        if window is None and action in ("go", "new") and url \
                and self.pick_browser(allow_pinned=False) is None:
            # only pinned (or no) browser windows: a new one where the user can see it
            wid = self.open_browser_window(url)
            try:
                _w, _r, address, _d, _t = self.browser_parts(wid)
                if address is not None:
                    self.agent_urls.append(text_of(address, 2000))
            except AgentError:
                pass
            return self.browser_state(wid, text_chars=1500)
        zen_window, root, address, doc, tabs = self.browser_parts(window)
        wid = zen_window["id"]
        if wid != (self.current_window() or {}).get("id") and action not in ("state", "text", "links"):
            self.zen(f"show {wid}", settle=0.2)
        old_url = text_of(address, 2000) if address is not None else None
        old_title = name_of(doc) if doc is not None else None
        if action == "state":
            return self.browser_state(wid)
        if action == "text":
            if doc is None:
                raise AgentError("no page in this window")
            return f"url: {old_url}\npage: {old_title}\n---\n" + self.page_text(doc, int(max_chars))
        if action == "links":
            if doc is None:
                raise AgentError("no page in this window")
            out = []
            for node in self.nodes(doc, ("link",), limit=8000):
                name = " ".join(name_of(node).split()) or " ".join(text_of(node).split())
                link = _safe(node.get_hyperlink)
                uri = _safe(lambda: link.get_uri(0), "") if link is not None else ""
                line = f"{self.ref_for(node)} {name or '(no text)'} -> {uri}"
                if query and str(query).lower() not in line.lower():
                    continue
                out.append(line)
                if len(out) >= int(limit):
                    break
            return "\n".join(out) or "no links" + (f" matching {query!r}" if query else "")
        if action == "go" and url and old_url and old_url not in self.agent_urls \
                and not old_url.startswith(("chrome://newtab", "about:blank", "about:newtab")) \
                and old_title not in (None, "", "New Tab", "New tab"):
            action = "new"  # the user's page stays open; this opens next to it
        if action in ("go", "new"):
            if action == "new":
                self.keys(["ctrl+t"])
                self.settle(0.3, 1.0)
                if not url:
                    return self.browser_state(wid)
                _w, _r, address, doc, _t = self.browser_parts(wid)
            if not url:
                raise AgentError("go needs a url")
            self.keys(["ctrl+l"])
            self.settle(0.05, 0.2)
            self.paste_text(str(url))
            self.keys(["Return"])
            self.wait_page(wid, old_url, old_title)
            try:
                _w, _r, address, _d, _t = self.browser_parts(wid)
                if address is not None:
                    self.agent_urls.append(text_of(address, 2000))
                    del self.agent_urls[:-40]
            except AgentError:
                pass
            self.show_window(wid)
            return self.browser_state(wid, text_chars=1500)
        if action == "tab":
            if tab is None:
                raise AgentError("tab needs a ref, a number (1 = first) or a title")
            chosen = None
            text = str(tab)
            if text.startswith("e"):
                chosen = self.node(text)
            elif text.isdigit() and 0 < int(text) <= len(tabs):
                chosen = tabs[int(text) - 1]
            else:
                chosen = next((t for t in tabs if text.lower() in name_of(t).lower()), None)
            if chosen is None:
                raise AgentError(f"no tab {tab!r}")
            if not self.activate(chosen):
                raise AgentError("couldn't switch tab")
            self.settle(0.2, 0.6)
            return self.browser_state(wid)
        keys = {"close": "ctrl+w", "back": "alt+Left", "forward": "alt+Right", "reload": "F5"}
        if action in keys:
            self.keys([keys[action]])
            if action != "close":
                self.wait_page(wid, old_url if action != "reload" else None,
                               old_title if action != "reload" else None, timeout=10)
            else:
                self.settle(0.3, 0.8)
            return self.browser_state(wid)
        raise AgentError("action is state, go, text, links, tab, new, close, back, forward or reload")

    def do_apps(self, query=None):
        """Installed apps (name and id), filtered by `query`."""
        code, out, _err = run([ZEN_OPEN, "--list"])
        lines = out.splitlines()
        if query:
            lines = [line for line in lines if query.lower() in line.lower()]
        return "\n".join(lines[:200]) or "no app matches"

    def do_launch(self, app, args=None, wait=10, observe=True):
        """Open an app by name ("files", "chrome", "calculator"...), optionally
        with files/URLs; waits for its window and returns it, with its
        controls (refs) so you can act at once without a snapshot. A list of
        apps opens them all at once."""
        if isinstance(app, (list, tuple)):
            if len(app) == 1:
                app = app[0]
            else:
                return self.launch_many([str(a) for a in app], wait)
        before = {w["id"] for w in self.zen_windows()}
        args = [str(a) for a in (args or [])]
        program = self.LAUNCH_BINARIES.get(str(app).lower(), str(app))
        if any(a.startswith("-") for a in args) and shutil.which(program):
            # flags (--new-window...): run the program itself
            subprocess.Popen([program] + args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                             start_new_session=True)
        else:
            args = [a for a in args if not a.startswith("-")]
            code, out, err = run([ZEN_OPEN, app] + args, timeout=20)
            if code:
                raise AgentError((err or out).strip() or f"could not open {app}")
        deadline = time.time() + float(wait)
        while time.time() < deadline:
            new = [w for w in self.zen_windows() if w["id"] not in before]
            if new:
                time.sleep(0.4)  # let the app draw its first frame
                opened = "opened " + window_line(self.find_zen_window(new[0]["id"]))
                if observe:
                    try:
                        shot = self.do_snapshot(window=new[0]["id"], max_lines=60)
                        if shot.startswith("window "):
                            shot = shot.split("\n", 1)[1] if "\n" in shot else ""
                        opened += "\n" + shot
                    except Exception:  # noqa: BLE001 - the window may not be readable yet
                        pass
                return opened
            time.sleep(0.1)
        return f"started {app} (no new window yet; it may reuse an open one)\n" + self.do_windows()

    def launch_many(self, apps, wait=10):
        """Starts several apps together and waits for all their windows (as
        long as the slowest one, not the sum)."""
        before = {w["id"] for w in self.zen_windows()}
        started = [(a, subprocess.Popen([ZEN_OPEN, a], stdout=subprocess.PIPE,
                                        stderr=subprocess.PIPE, text=True,
                                        start_new_session=True)) for a in apps]
        failed = []
        for a, process in started:
            try:
                _out, err = process.communicate(timeout=20)
            except subprocess.TimeoutExpired:
                process.kill()
                err = "timed out"
            if process.returncode:
                failed.append(f"{a}: {(err or '').strip() or 'could not open'}")
        expected = len(apps) - len(failed)
        deadline = time.time() + float(wait)
        new = []
        while time.time() < deadline:
            new = [w for w in self.zen_windows() if w["id"] not in before]
            if len(new) >= expected:
                time.sleep(0.4)  # let them draw
                break
            time.sleep(0.1)
        lines = ["opened " + window_line(w) for w in new]
        if len(new) < expected:
            lines.append(f"{expected - len(new)} app(s) still starting (or reused an open window)")
        return "; ".join(lines + failed)  # one line: do shows each step's first

    def do_open(self, target, wait=4):
        """Open a file, folder or URL in its default app (a folder: the Files
        app). Waits for the window it lands in and returns it, so there's no
        need to look again."""
        before = {w["id"]: w.get("title") for w in self.zen_windows()}
        code, out, err = run([ZEN_OPEN, target], timeout=20)
        if code:
            raise AgentError((err or out).strip() or f"could not open {target}")
        deadline = time.time() + float(wait)
        while time.time() < deadline:
            windows = self.zen_windows()
            new = [w for w in windows if w["id"] not in before]
            # a new window, or an open one (a browser tab) whose title changed
            changed = new or [w for w in windows if w.get("focused") and
                              w["id"] in before and before[w["id"]] != w.get("title")]
            if changed:
                time.sleep(0.3)  # let it draw
                return f"opened {target} in " + window_line(self.find_zen_window(changed[0]["id"]))
            time.sleep(0.1)
        return f"opened {target} (no window change seen yet; it may still be loading)"

    def do_lock_screen(self):
        """Lock the screen now (as Super+L): every window hides behind a
        password panel until the user unlocks. You can't unlock it, and every
        other tool refuses while it's locked."""
        lock_app = os.path.realpath(os.path.join(
            os.path.dirname(os.path.abspath(__file__)), "..", "lock", "zen-lock"))
        subprocess.Popen([lock_app], start_new_session=True,
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        return "locked the screen"

    def do_home(self):
        """Show or hide the app launcher (Home view)."""
        hook = os.path.expanduser("~/.config/zen-desktop/hooks/home-toggle")
        run([hook])
        return "toggled Home"

    # ---- waiting

    def do_wait(self, text=None, window=None, gone=None, timeout=10):
        """Wait until something is true: text (appears in the focused window,
        or in `window`), window (an app/title opens), gone (a ref or text
        disappears). Returns as soon as it holds."""
        text = None if text is None else str(text)
        gone = None if gone is None else str(gone)
        deadline = time.time() + float(timeout)
        while True:
            try:
                if window and not text:
                    w = self.find_zen_window(window)
                    return "window open: " + window_line(w)
                if text:
                    w = self.find_zen_window(window)
                    root = self.accessible_window(w)
                    for kind, role, name, value, node, states in self.walk(root):
                        if text.lower() in name.lower() or (
                                isinstance(value, str) and text.lower() in value.lower()):
                            ref = self.ref_for(node) if kind != "text" else ""
                            return f'found {ref} {role} "{name[:150]}"'.replace("  ", " ")
                if gone:
                    if gone in self.refs:
                        if _safe(self.refs[gone].get_role_name) is None or not has(
                                states_of(self.refs[gone]), Atspi.StateType.SHOWING):
                            return f"{gone} is gone"
                    else:
                        root = self.accessible_window(self.find_zen_window(None))
                        if not any(gone.lower() in i[2].lower() for i in self.walk(root)):
                            return f"{gone!r} is gone"
            except AgentError:
                pass
            if time.time() > deadline:
                raise AgentError(f"timed out after {timeout}s")
            time.sleep(0.1)

    # ---- batches and macros

    def do_do(self, steps, stop_on_error=True, observe=True):
        """Run several actions in one call. steps: a list like
        [{"click": "e4"}, {"set_text": ["e7", "hello"]}, {"key": "Return"},
        {"wait": {"text": "Saved"}}, {"launch": "files"}]; any method works,
        with its arguments as a dict, a list, or one value. A step may add
        "expect": "some text" to check that text is then on screen. Stops at
        the first failure and says where."""
        # plain launches in a row start together ("open X and Y")
        merged = []
        for step in steps:
            plain = (isinstance(step, dict) and list(step) == ["launch"]
                     and isinstance(step["launch"], str))
            if plain and merged and merged[-1].get("_launches"):
                merged[-1]["_launches"].append(step["launch"])
            elif plain:
                merged.append({"_launches": [step["launch"]]})
            else:
                merged.append(step)
        steps = [{"launch": {"app": s["_launches"]}} if "_launches" in s and len(s["_launches"]) > 1
                 else {"launch": s["_launches"][0]} if "_launches" in s else s for s in merged]
        results = []
        last_window = None
        for n, step in enumerate(steps, 1):
            step = dict(step)
            expect = step.pop("expect", None)
            if isinstance(step.get("method"), str):
                # also {"method": "click", "ref": "e4"}, as models often write it
                method = step.pop("method")
                step = {method: step.pop("args", None) or step.pop("params", None) or step}
            if len(step) != 1:
                raise AgentError(f"step {n} should name one method: {step}")
            method, args = next(iter(step.items()))
            handler = self.methods.get(method)
            if handler is None:
                raise AgentError(f"step {n}: unknown method {method!r}")
            params = to_params(handler, args)
            if "observe" in handler.__code__.co_varnames:
                params.setdefault("observe", False)
            try:
                seen_before = self.count_text(expect) if expect else 0
                out = self.call(method, params)
                results.append(f"{n}. {method}: {str(out).splitlines()[0] if out else 'ok'}")
                if expect:
                    deadline = time.time() + 3
                    while self.count_text(expect) <= seen_before:
                        if time.time() > deadline:
                            raise AgentError(f"expected {expect!r} to appear; it didn't")
                        time.sleep(0.1)
                        self.pump()
                    results.append(f"   saw {expect!r}")
            except AgentError as error:
                results.append(f"{n}. {method} FAILED: {error}")
                if stop_on_error:
                    results.append(f"stopped; steps {n + 1}-{len(steps)} not run")
                    break
            last_window = None
        if observe:
            results.append(self.observe(last_window))
        return "\n".join(results)

    def count_text(self, text, window=None):
        """How many elements of the focused window show `text` now."""
        try:
            root = self.accessible_window(self.find_zen_window(window))
        except AgentError:
            return 0
        wanted = text.lower()
        return sum(1 for kind, role, name, value, node, states in self.walk(root)
                   if wanted in name.lower()
                   or (isinstance(value, str) and wanted in value.lower()))

    def do_macro(self, action, name=None, steps=None, args=None):
        """Remember a working sequence of steps under a name and replay it
        later in one call: action = save (name; steps as for 'do', or leave
        steps out to save what was just done: the actions since the request
        began, controls by name) | run (name; args fill {0}, {1}... in the
        steps) | show (name) | list | delete (name)."""
        macros = read_json(MACROS_FILE, {})
        if action == "list":
            return "\n".join(f"{k}: {json.dumps(v)[:200]}" for k, v in macros.items()) or "none yet"
        if not name:
            raise AgentError("name is needed")
        if action == "show":
            if name not in macros:
                raise AgentError(f"no macro {name!r}")
            return json.dumps(macros[name], indent=1)
        if action == "save":
            if not steps:
                # what this request did; if nothing (e.g. "remember that"),
                # what the one before did
                marks = self.journal_marks[-2:] or [time.time() - 300]
                for since in reversed(marks):
                    steps = [step for at, step in self.journal
                             if at >= since and "macro" not in step and "layout" not in step]
                    if steps:
                        break
                if not steps:
                    raise AgentError("nothing was done since the request began; give steps")
            macros[name] = steps
        elif action == "delete":
            macros.pop(name, None)
        elif action == "run":
            if name not in macros:
                raise AgentError(f"no macro {name!r}; have: {', '.join(macros) or 'none'}")
            filled = json.loads(fill(json.dumps(macros[name]), args or []))
            return self.do_do(filled)
        else:
            raise AgentError("action is save, run, list or delete")
        os.makedirs(DATA_DIR, exist_ok=True)
        with open(MACROS_FILE, "w") as file:
            json.dump(macros, file, indent=1)
        if action == "save":
            return f"saved {name} ({len(steps)} steps): " + json.dumps(steps)[:300]
        return f"{action}d {name}"

    # ---- the rest of the system

    def do_files(self, action="list", path=None, query=None, to=None, content=False,
                 limit=30):
        """Files without the file manager (fast): action = list (path, default
        home) | search (query: words in the name, newest first; content=true
        searches inside documents) | recent (files used, saved or downloaded
        lately, newest first; query narrows by name, path by folder) | info
        (path) | open (path) | copy / move (path, to) | mkdir (path) | trash
        (path; asks first). Paths may start with ~."""
        home = os.path.expanduser("~")
        where = os.path.abspath(os.path.expanduser(str(path))) if path else home
        limit = int(limit)
        if action == "list":
            if not os.path.isdir(where):
                raise AgentError(f"not a folder: {where}")
            entries = []
            for entry in os.scandir(where):
                if entry.name.startswith("."):
                    continue
                try:
                    st = entry.stat()
                except OSError:
                    continue
                entries.append((-st.st_mtime, entry.name, entry.is_dir(), st))
            entries.sort()  # newest first, folders among the files
            lines = [f"{where} (newest first):"]
            for _m, name, is_dir, st in entries[:limit]:
                when = time.strftime("%d %b %Y %H:%M", time.localtime(st.st_mtime))
                lines.append(f"  {name}/  {when}" if is_dir
                             else f"  {name}  {human_size(st.st_size)}  {when}")
            if len(entries) > limit:
                lines.append(f"  ... {len(entries) - limit} more")
            return "\n".join(lines)
        if action == "search":
            if not query:
                raise AgentError("give query")
            if content:
                code, out, _err = run(["localsearch", "search", "--limit", str(limit), str(query)], timeout=15)
                paths = [line.strip()[7:] for line in out.splitlines() if line.strip().startswith("file://")]
                paths = [urllib.parse.unquote(p_) for p_ in paths if not SKIP_PARTS.intersection(p_.split("/"))]
                return "\n".join(paths[:limit]) or f"no documents mention {query!r}"
            # each word must start a word in the name ("cv" finds My_CV.pdf,
            # not numericValue.ts)
            words = [re.compile(r"(?<![a-z0-9])" + re.escape(w)) for w in str(query).lower().split()]
            found, deadline = [], time.time() + 2.5
            roots = [where]
            if where == home:  # people's own folders first, code projects last
                own = [os.path.join(home, d) for d in ("Desktop", "Documents", "Downloads",
                       "Pictures", "Music", "Videos")]
                roots = [d for d in own if os.path.isdir(d)] + [home]
            seen = set()
            for rank, start in enumerate(roots):
              for root, dirs, files in os.walk(start):
                if root in seen:
                    dirs[:] = []
                    continue
                seen.add(root)
                dirs[:] = [d for d in dirs if not d.startswith(".") and d not in SKIP_PARTS
                           and os.path.join(root, d) not in seen]
                if root != where and any(os.path.exists(os.path.join(root, marker)) for marker in PROJECT_MARKERS):
                    dirs[:] = []  # a code project: only its top level
                for name in dirs + files:
                    if all(w.search(name.lower()) for w in words):
                        full = os.path.join(root, name)
                        try:
                            own = start != home or rank == 0 and len(roots) == 1
                            found.append((own, os.path.getmtime(full), full + ("/" if name in dirs else "")))
                        except OSError:
                            pass
                if time.time() > deadline:
                    break
              if time.time() > deadline:
                  break
            found.sort(reverse=True)
            more = " (stopped early; narrow with path=)" if time.time() > deadline else ""
            return ("\n".join(f for _r, _m, f in found[:limit]) or f"nothing named like {query!r}") + more
        if action == "recent":
            return self.recent_files(query, where if path else None, limit)
        if action == "info":
            st = os.stat(where)
            kind = "folder" if os.path.isdir(where) else (mimetypes.guess_type(where)[0] or "file")
            return (f"{where}: {kind}, {human_size(st.st_size)}, changed "
                    f"{time.strftime('%d %b %Y %H:%M', time.localtime(st.st_mtime))}")
        if action == "open":
            return self.do_open(where)
        if action == "mkdir":
            os.makedirs(where, exist_ok=True)
            return f"made {where}"
        if action in ("copy", "move"):
            if not to:
                raise AgentError("give to (a folder or a new path)")
            target = os.path.abspath(os.path.expanduser(str(to)))
            if os.path.isdir(target):
                target = os.path.join(target, os.path.basename(where.rstrip("/")))
            if os.path.exists(target):
                raise AgentError(f"{target} already exists; pick another name")
            if action == "copy":
                (shutil.copytree if os.path.isdir(where) else shutil.copy2)(where, target)
            else:
                shutil.move(where, target)
            return f"{'copied' if action == 'copy' else 'moved'} {where} to {target}"
        if action == "trash":
            code, out, err = run(["gio", "trash", where], timeout=10)
            if code:
                raise AgentError((err or out).strip() or "could not trash it")
            return f"moved {where} to the Trash (restore it from Trash in Files)"
        raise AgentError("action is list, search, info, open, copy, move, mkdir or trash")

    def recent_files(self, query=None, folder=None, limit=30):
        """Files used lately (GNOME's recent list) plus the newest files in
        the user's own folders, newest first."""
        home = os.path.expanduser("~")
        seen = {}
        xbel = os.path.join(home, ".local/share/recently-used.xbel")
        try:
            with open(xbel, encoding="utf-8", errors="replace") as file:
                for href, when in re.findall(r'href="file://([^"]+)"[^>]*?modified="([^"]+)"', file.read()):
                    path = urllib.parse.unquote(href)
                    if os.path.isfile(path):
                        stamp = _safe(lambda: time.mktime(time.strptime(when[:19], "%Y-%m-%dT%H:%M:%S"))
                                      - time.timezone, 0)
                        seen[path] = max(seen.get(path, 0), stamp)
        except OSError:
            pass
        for name in ("Desktop", "Documents", "Downloads", "Pictures", "Music", "Videos"):
            top = os.path.join(home, name)
            for root, dirs, files in os.walk(top):
                dirs[:] = [d for d in dirs if not d.startswith(".") and d not in SKIP_PARTS]
                if root.count(os.sep) - top.count(os.sep) >= 2:
                    dirs[:] = []
                for f in files:
                    if f.startswith(".") or f.endswith((".part", ".crdownload", ".tmp")):
                        continue
                    full = os.path.join(root, f)
                    m = _safe(lambda: os.path.getmtime(full), 0)
                    seen[full] = max(seen.get(full, 0), m)
        items = sorted(seen.items(), key=lambda kv: -kv[1])
        if folder:
            items = [kv for kv in items if kv[0].startswith(folder.rstrip("/") + "/")]
        if query:
            words = [re.compile(r"(?<![a-z0-9])" + re.escape(w)) for w in str(query).lower().split()]
            items = [kv for kv in items if all(w.search(os.path.basename(kv[0]).lower()) for w in words)]
        now = time.time()

        def ago(t):
            d = now - t
            if d < 3600:
                return f"{max(1, int(d // 60))} min ago"
            if d < 86400:
                return f"{int(d // 3600)} h ago"
            return time.strftime("%d %b", time.localtime(t))
        lines = [f"{path}  ({ago(t)})" for path, t in items[:int(limit)]]
        return "\n".join(lines) or "no recent files"

    def do_clipboard(self, text=None):
        """Read the clipboard, or set it to `text`."""
        if text is None:
            code, out, _err = run(["wl-paste", "--no-newline"], timeout=3)
            return out if code == 0 else "(clipboard empty)"
        subprocess.Popen(["wl-copy"], stdin=subprocess.PIPE, text=True,
                         start_new_session=True).communicate(text, timeout=3)
        return f"clipboard set ({len(text)} characters)"

    # ---- watches: tell the user later

    def do_watch(self, action="add", text=None, window=None, gone=None, minutes=None,
                 say=None, id=None):
        """Tell the user later, in the background (returns at once): when
        `text` shows up in `window` (default: the focused one; terminals
        too), when `gone` text disappears, when a `window` opens, or after
        `minutes` (a reminder). `say` is what to tell them. action = add |
        list | cancel (id). Use it for 'tell me when the download/build
        finishes' and 'remind me in 10 minutes to ...'."""
        if action == "list":
            if not self.watches:
                return "no watches"
            return "\n".join(f"{wid}: {w['about']}" for wid, w in self.watches.items())
        if action == "cancel":
            if id is None:
                n = len(self.watches)
                for w in self.watches.values():
                    w["cancel"] = True
                self.watches.clear()
                self.save_reminders()
                return f"cancelled {n} watch(es)"
            watch = self.watches.get(str(id))
            if not watch:
                raise AgentError(f"no watch {id}; see watch action=list")
            watch["cancel"] = True
            self.watches.pop(str(id), None)
            self.save_reminders()
            return f"cancelled {id}"
        if not (text or gone or window or minutes):
            raise AgentError("give text, gone, window or minutes")
        spec = {"text": None if text is None else str(text),
                "gone": None if gone is None else str(gone), "cancel": False}
        if minutes is not None:
            spec["due"] = time.time() + float(minutes) * 60
            spec["about"] = f"in {float(minutes):g} min: {say or 'reminder'}"
        else:
            if spec["text"] or spec["gone"]:
                target = self.find_zen_window(window)
                spec["window"] = target["id"]
                spec["app"] = app_label(target)
                spec["start"] = self.watch_count(spec)
            else:
                spec["window_query"] = str(window)
                spec["open_at_start"] = {w["id"] for w in self.zen_windows()
                                         if window_matches(w, str(window))}
            what = (f"{spec['text']!r} shows in {spec['app']}" if spec["text"] else
                    f"{spec['gone']!r} goes from {spec['app']}" if spec["gone"] else
                    f"a {window} window opens")
            spec["about"] = f"when {what}" + (f": {say}" if say else "")
        spec["say"] = say
        wid = self.start_watch(spec)
        return f"watching ({wid}) {spec['about']}; I'll tell the user then"

    def start_watch(self, spec):
        self.watch_seq += 1
        wid = f"w{self.watch_seq}"
        self.watches[wid] = spec
        threading.Thread(target=self.watch_loop, args=(wid, spec), daemon=True).start()
        self.save_reminders()
        return wid

    def save_reminders(self):
        """Timed reminders outlive restarts and logouts (watches on windows can't)."""
        due = [{"due": w["due"], "say": w.get("say"), "about": w["about"]}
               for w in list(self.watches.values()) if "due" in w and not w["cancel"]]
        _safe(lambda: write_json(REMINDERS_FILE, due))

    def load_reminders(self):
        for item in read_json(REMINDERS_FILE, []):
            late = time.time() - item["due"]
            if late > 12 * 3600:
                continue  # long gone: don't nag about yesterday
            spec = {"due": item["due"], "say": item.get("say"), "cancel": False,
                    "about": item.get("about", "reminder"), "text": None, "gone": None}
            if late > 0:
                spec["say"] = (spec["say"] or "Reminder") + " (while you were away)"
            self.start_watch(spec)

    def watch_count(self, spec):
        """How often the watched text is in its window now (None: window gone)."""
        w = next((x for x in self.zen_windows() if x["id"] == spec["window"]), None)
        if w is None:
            return None
        screen = self.terminal_text(w)
        if screen is None and not spec.get("ocr"):
            try:
                root = self.accessible_window(w)
                screen = "\n".join(f"{i[2]} {i[3] if isinstance(i[3], str) else ''}"
                                   for i in self.walk(root))
            except AgentError:
                spec["ocr"] = True  # no text interface (games, some terminals): read pixels
        if screen is None:
            _w, path = self.capture(w["id"])
            screen = "\n".join(item["text"] for item in self.ocr_items(path))
        return screen.lower().count((spec["text"] or spec["gone"]).lower())

    def watch_loop(self, wid, spec):
        deadline = time.time() + 6 * 3600
        message = None
        while not spec["cancel"] and time.time() < deadline:
            time.sleep(1.0)
            try:
                with self.lock:
                    if "due" in spec:
                        if time.time() >= spec["due"]:
                            message = spec["say"] or "Reminder"
                    elif "window_query" in spec:
                        new = [w for w in self.zen_windows()
                               if window_matches(w, spec["window_query"])
                               and w["id"] not in spec["open_at_start"]]
                        if new:
                            message = spec["say"] or f"{app_label(new[0])} is open"
                    else:
                        count = self.watch_count(spec)
                        if count is None:
                            message = f"{spec['app']} closed before that happened"
                        elif spec["text"] and count > (spec["start"] or 0):
                            message = spec["say"] or f"{spec['text']} in {spec['app']}"
                        elif spec["gone"] and count == 0:
                            message = spec["say"] or f"{spec['gone']} is gone in {spec['app']}"
            except Exception:  # noqa: BLE001 (a window mid-change: look again)
                pass
            if message:
                break
        self.watches.pop(wid, None)
        self.save_reminders()
        if message and not spec["cancel"]:
            self.tell(message)

    def tell(self, message):
        """Tell the user now: a notification, and spoken (unless voice is off).
        Logged, so Hermes knows what "it" means in a follow-up."""
        run(["notify-send", "-a", "Atrium", "Atrium", message])
        told = read_json(TOLD_FILE, [])[-9:] + [{"ts": time.time(), "text": message}]
        _safe(lambda: write_json(TOLD_FILE, told))
        try:
            with open(os.path.expanduser("~/.config/zen-desktop/voice")) as file:
                if file.read().strip() == "off":
                    return
        except OSError:
            pass
        _safe(lambda: subprocess.Popen([ZEN_SAY, message], start_new_session=True,
                                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL))

    def do_agents(self, action="list", name=None, text=None, to=None):
        """The AI agents on the desktop and their shared board. action: list
        (default: who is open, who is working on what, the windows each is
        using, recent messages) | message (text, to: an agent's name, or
        everyone) | open (name: an agent, or a Hermes profile) | close (name)
        | new (name, text: what it is for; opens it). Check it before taking
        over a window, and message an agent whose work overlaps yours."""
        me = getattr(self, "by", None) or "someone"
        action = (action or "list").lower()
        if action == "message":
            if not text:
                raise AgentError("message needs text")
            if (to or "").strip().lower() in ("everyone", "all", "everybody", "*"):
                to = None
            if to and agent_board.by_name(to) is None:
                raise AgentError(f"no agent called {to!r}; see agents action=list")
            agent_board.post(me, text, to)
            return f"posted to {to or 'everyone'}"
        if action in ("open", "close"):
            slug = agent_board.by_name(name or "")
            if slug is None:
                raise AgentError(f"no agent called {name!r}; see agents action=list")
            if action == "open":
                agent_board.launch(slug)
                return f"opened {agent_board.info(slug)['name']} on the dock"
            if not agent_board.close(slug):
                raise AgentError("Atrium can't be closed")
            return f"closed {agent_board.info(slug)['name']}"
        if action == "new":
            try:
                slug = agent_board.create(name or "", text or "")
            except (ValueError, RuntimeError) as error:
                raise AgentError(str(error))
            agent_board.launch(slug)
            return f"created {agent_board.info(slug)['name']} and opened it on the dock"
        if action != "list":
            raise AgentError("action: list | message | open | close | new")
        board = agent_board.board()
        titles = {str(w["id"]): w.get("title") or w.get("app_id") or ""
                  for w in self.zen_windows()}
        now = time.time()
        lines = []
        for slug in agent_board.profiles():
            a = agent_board.info(slug)
            entry = board.get(slug)
            if entry is None:
                lines.append(f"{a['name']}: closed" + (" (desktop tools)" if a["desktop"] else ""))
                continue
            line = f"{a['name']}: " + (f"working on “{entry.get('task') or '?'}”"
                                       if entry.get("status") == "working" else "free")
            using = [w for w, ts in entry.get("windows", {}).items()
                     if now - ts < agent_board.WINDOW_HOLD and w in titles]
            if using:
                line += " · using " + ", ".join(f"{w} ({titles[w][:30]})" for w in using)
            lines.append(line)
        recent = agent_board.messages(since=now - 3600)[-10:]
        if recent:
            lines.append("Messages (last hour):")
            lines += [f"  {time.strftime('%H:%M', time.localtime(m['ts']))} {m['from']}"
                      f" → {m.get('to') or 'everyone'}: {m['text']}" for m in recent]
        return "\n".join(lines)

    def do_notify(self, title, body=""):
        """Show a notification to the user."""
        run(["notify-send", "-a", "Zen agent", title, body])
        return "notified"

    def do_note(self, action="add", text="", title="", id=None):
        """Notes pinned in the room, each its own small window: action add
        (text, title?) pins one in front of the user; list shows them; remove
        (id) puts one away; show brings them all in front of the user, side by
        side; append (id, or title words in `title`; text) adds a line to one. For things to keep in view: a to-do list, a phone number, a
        reminder."""
        notes_dir = os.path.expanduser("~/.local/state/zen/notes")
        if action == "list":
            lines = []
            for name in sorted(os.listdir(notes_dir)) if os.path.isdir(notes_dir) else []:
                note = read_json(os.path.join(notes_dir, name), None) if name.endswith(".json") else None
                if note:
                    first = (note.get("text") or "").strip().splitlines()[:1]
                    lines.append(f'{note["id"]}: {note.get("title") or "Note"}'
                                 + (f" — {first[0][:80]}" if first else ""))
            return "\n".join(lines) or "no notes"
        if action == "remove":
            if not id:
                raise AgentError("give the note's id (note action=list shows them)")
            subprocess.Popen([ZEN_NOTE, "--remove", str(id)], start_new_session=True,
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            return f"put note {id} away"
        if action == "append":
            if not text:
                raise AgentError("give the text to add")
            found = None
            names = sorted(os.listdir(notes_dir)) if os.path.isdir(notes_dir) else []
            notes = [read_json(os.path.join(notes_dir, n), None) for n in names if n.endswith(".json")]
            notes = [n for n in notes if n]
            if id:
                found = next((n for n in notes if n["id"] == str(id)), None)
            elif title:
                words = str(title).lower().split()
                found = next((n for n in notes if all(w in (n.get("title") or "").lower()
                                                      for w in words)), None)
            elif len(notes) == 1:
                found = notes[0]
            if found is None:
                raise AgentError("which note? " + (self.do_note("list") if notes else "there are no notes"))
            run([ZEN_NOTE, "--append", found["id"], str(text)], timeout=10)
            after = read_json(os.path.join(notes_dir, found["id"] + ".json"), found)
            return f'note {found["id"]} "{after.get("title") or "Note"}" now reads:\n{after.get("text", "")}'
        if action == "show":
            notes = [w for w in self.zen_windows() if w.get("app_id") == "dev.atrium.Note"]
            if not notes:
                return "no notes are pinned"
            # close in front, without moving anything else
            self.do_arrange(layout="row", windows=[w["id"] for w in notes],
                            _distance=0.85, _clear=False)
            return f"brought {len(notes)} note(s) in front of the user, side by side"
        if action != "add":
            raise AgentError("action is add, list, show, append or remove")
        note_id = uuid.uuid4().hex[:8]
        before = {w["id"] for w in self.zen_windows()}
        # its own session: the first note starts the notes app, which stays
        subprocess.Popen([ZEN_NOTE, "--id", note_id, "--title", str(title or ""),
                          "--by", getattr(self, "by", None) or "AI", "--add", str(text or "")],
                         start_new_session=True,
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        deadline = time.time() + 6
        while time.time() < deadline:
            new = [w for w in self.zen_windows()
                   if w["id"] not in before and w.get("app_id") == "dev.atrium.Note"]
            if new:
                return f"pinned note {note_id} in " + window_line(new[0])
            time.sleep(0.1)
        return f"pinned note {note_id} (its window is still opening)"

    def do_notifications(self, limit=10):
        """Recent desktop notifications (newest last): app, title, text, time."""
        notes = read_json(NOTIFICATIONS_FILE, [])[-int(limit):]
        if not notes:
            return "no notifications"
        return "\n".join(
            f'{time.strftime("%H:%M:%S", time.localtime(n.get("ts", 0)))} '
            f'{n.get("app") or "?"}: {n.get("summary", "")}'
            + (f' — {n["body"]}' if n.get("body") else "") for n in notes)

    def do_volume(self, level=None, mute=None):
        """Read or set the output volume: level 0-100, mute true/false."""
        if level is not None:
            run(["wpctl", "set-volume", "@DEFAULT_AUDIO_SINK@", f"{float(level) / 100:.2f}"])
        if mute is not None:
            run(["wpctl", "set-mute", "@DEFAULT_AUDIO_SINK@", "1" if mute else "0"])
        _c, out, _e = run(["wpctl", "get-volume", "@DEFAULT_AUDIO_SINK@"])
        return out.strip()

    def do_media(self, command="status"):
        """Control music/video players: play, pause, play-pause, next,
        previous, stop, status."""
        if not shutil.which("playerctl"):
            return media_dbus(command)
        code, out, err = run(["playerctl", command] if command != "status"
                             else ["playerctl", "metadata", "--format",
                                   "{{status}}: {{artist}} - {{title}}"])
        return (out or err).strip() or "no player"

    def do_shell(self, command, timeout=30):
        """Run a shell command and return its output (for anything files,
        settings or command-line tools do faster than the GUI)."""
        result = subprocess.run(["bash", "-lc", command], capture_output=True,
                                text=True, timeout=float(timeout))
        out = (result.stdout + result.stderr)[-8000:]
        return f"exit {result.returncode}\n{out}"

    def do_screenshot(self, window=None, path=None):
        """A picture, for when the text view isn't enough (images, canvases,
        games). With `window` (id or app name): just that window, fast
        (~50 ms), its pixels matching click_at coordinates. Without: what the
        headset shows (~2 s). Returns the file path."""
        if window is not None:
            w = self.find_zen_window(window)
            target = os.path.join(RUNTIME_DIR, f"zen-capture-{w['id']}.png")
            for leftover in (target, target + ".failed"):
                try:
                    os.unlink(leftover)
                except OSError:
                    pass
            self.zen(f"capture {w['id']}", settle=0)
            deadline = time.time() + 1.5
            while time.time() < deadline:
                if os.path.exists(target):
                    with open(target, "rb") as f:
                        header = f.read(24)   # PNG: width and height at 16..24
                    width, height = struct.unpack(">II", header[16:24])
                    if path:
                        shutil.copy(target, path)
                        target = path
                    return (f"{target} ({width}x{height} px = click_at coordinates, "
                            f"window {w['id']})")
                if os.path.exists(target + ".failed"):
                    raise AgentError(f"window {w['id']} has no picture yet")
                time.sleep(0.01)
            # an older Zen without "capture": fall back to the headset view
        code, out, err = run([SNAP, "agent"], timeout=60)
        lines = [line for line in (out + err).splitlines() if line.endswith((".jpg", ".png"))]
        if not lines:
            raise AgentError("screenshot failed: " + (err or out)[-300:])
        if path:
            shutil.copy(lines[-1], path)
            return path
        return lines[-1]


# --------------------------------------------------------------- utilities

def window_matches(w, query):
    """Whether a Zen window is the one `query` (app or title words) names."""
    wanted = str(query).lower().strip()
    wanted = ALIASES.get(wanted, wanted)
    app = (w.get("app_id") or "").lower().replace("-", "")
    return wanted.replace("-", "") in app or wanted in (w.get("title") or "").lower()


def app_label(w):
    """A short name for a window's app: Calculator, Files, Chrome..."""
    app = (w.get("app_id") or "").split(".")[-1]
    names = {"nautilus": "Files", "google-chrome": "Chrome", "kitty": "Terminal",
             "texteditor": "Text Editor", "hermes": "Atrium"}
    return names.get(app.lower(), app[:1].upper() + app[1:])


_shell_cache = {"mtime": None, "shell": None}
_automated = {}


def is_automated(w):
    """A window another program drives: a browser started with a remote
    debugging port or automation switch (a bot's own browser). The AI
    leaves those alone unless named by id."""
    pid = w.get("pid") or 0
    if pid <= 0:
        return False
    try:
        key = (pid, os.stat(f"/proc/{pid}").st_ctime)  # a reused pid is a new process
    except OSError:
        return False
    if key not in _automated:
        try:
            with open(f"/proc/{pid}/cmdline", "rb") as f:
                cmdline = f.read().decode(errors="replace")
        except OSError:
            return False
        _automated[key] = ("--remote-debugging-port" in cmdline or "--enable-automation" in cmdline
                           or "--remote-debugging-pipe" in cmdline)
    return _automated[key]



def side_of(w):
    """Where a window is around the user: ahead, left, right, far left, far
    right or behind ("the one on the left")."""
    if w.get("kind", "app") != "app" or not w.get("placed", True) or not w.get("center"):
        return None
    try:
        mtime = os.stat(SHELL_FILE).st_mtime
        if mtime != _shell_cache["mtime"]:
            _shell_cache["shell"] = json.load(open(SHELL_FILE))
            _shell_cache["mtime"] = mtime
        shell = _shell_cache["shell"]
    except (OSError, ValueError):
        return None
    head, forward = shell.get("head", [0, 1.2, 0]), shell.get("forward", [0, 0, -1])
    dx, dz = w["center"][0] - head[0], w["center"][2] - head[2]
    fx, fz = forward[0], forward[2]
    angle = math.degrees(math.atan2(dx * -fz + dz * fx, dx * fx + dz * fz))
    if abs(angle) > 100:
        return "behind"
    if abs(angle) < 15:
        return "ahead"
    side = "right" if angle > 0 else "left"
    return ("far " + side) if abs(angle) > 55 else side


def window_line(w):
    title = (w.get("title") or "").strip()
    flags = []
    if w.get("focused"):
        flags.append("focused")
    side = side_of(w)
    if side:
        flags.append(side)
    if is_automated(w):
        flags.append("run by a bot: leave alone")
    if w.get("locked"):
        flags.append("locked: stays put")
    if w.get("tiled"):
        flags.append("in the grid")
    elif w.get("untiled") and read_json(SHELL_FILE, {}).get("tiling"):
        flags.append("taken out of the grid by the user: leave it there")
    if w.get("fullscreen"):
        flags.append("fullscreen (theatre)")
    if w.get("kind", "app") == "app":  # the controller's ray: "this" window
        if w.get("pointed"):
            flags.append("pointed at")
        elif 0 < time.time() - (w.get("pointed_left") or 0) < POINTED_RECENT:
            flags.append(f"pointed at {time.time() - w['pointed_left']:.0f}s ago")
    kind = w.get("kind", "app")
    if kind != "app":
        flags.append(kind)
    size = f"{w.get('width', 0)}x{w.get('height', 0)}"
    return (f"window {w['id']} {w.get('app_id') or '?'} \"{title[:80]}\" {size}"
            + (f" [{', '.join(flags)}]" if flags else ""))


def activate(node, keyboard=True):
    action = _safe(node.get_action_iface)
    if action is not None:
        count = _safe(action.get_n_actions, 0)
        names = [(_safe(lambda k=k: action.get_action_name(k), "") or "").lower()
                 for k in range(count)]
        index = next((k for k, n in enumerate(names) if n in CLICK_ACTIONS), None)
        if index is None and count and not any("scroll" in n or "." in n for n in names[:1]):
            index = 0  # an app's own name for its main action
        if index is not None and _safe(lambda: action.do_action(index), False):
            return True
    component = _safe(node.get_component_iface)
    if component is not None and keyboard:
        grabbed = _safe(component.grab_focus, False)
        if grabbed or has(states_of(node), Atspi.StateType.FOCUSED):
            return run([ZEN_TYPE, "--key", "Return"])[0] == 0
    return False


def to_params(handler, args):
    if isinstance(args, dict):
        return dict(args)
    names = [n for n in handler.__code__.co_varnames[1:handler.__code__.co_argcount]]
    if isinstance(args, list):
        return dict(zip(names, args))
    if args is None:
        return {}
    return {names[0]: args}


def fill(text, args):
    for n, value in enumerate(args):
        text = text.replace("{" + str(n) + "}", json.dumps(str(value))[1:-1])
    return text


def media_dbus(command):
    return "playerctl is not installed"
