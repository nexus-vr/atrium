"""Atrium's agents: who they are, which are open, and the board they share.

Atrium is the main agent (the white orb in the middle of the dock). Every
other Hermes profile can be opened as an agent beside it: its own panel
(zen-hermes --agent NAME), its own chats, memory and history, its Hermes
colour on the orb. New agents are new Hermes profiles cloned from Atrium.

The board ($XDG_RUNTIME_DIR/zen-agents.json) is where they see each other:
who's open, who's working on what, which windows each is using. Messages
between agents go in zen-agents-messages.jsonl. Panels keep their own entry
up to date; anything can read it.

Plain Python (no extra packages): the panels, the voice service, the bar and
the desktop tools all use it.
"""

import fcntl
import json
import os
import re
import subprocess
import time

HOME = os.path.expanduser("~")
PROFILES_DIR = os.path.join(HOME, ".hermes", "profiles")
CONFIG = os.path.join(HOME, ".config", "zen-desktop", "agents.json")
RUNTIME_DIR = os.environ.get("XDG_RUNTIME_DIR", f"/run/user/{os.getuid()}")
BOARD = os.path.join(RUNTIME_DIR, "zen-agents.json")
MESSAGES = os.path.join(RUNTIME_DIR, "zen-agents-messages.jsonl")
STATE_DIR = os.path.join(HOME, ".local", "state", "zen")
PANEL = os.path.join(os.path.dirname(os.path.dirname(os.path.realpath(__file__))),
                     "hermes", "zen-hermes")

MAIN = "atrium"
# Hermes's default profile lives in ~/.hermes itself (Hermes's own agent)
DEFAULT = "default"
DEFAULT_NAMES = {DEFAULT: "Hermes"}
# OpenAI voices that both the realtime model (calls) and the TTS model
# (spoken replies) know. Atrium keeps marin; a new agent is given one by name
# the first time it is opened, and that choice is saved in agents.json
# ("voices"), so it never changes unless the user picks another in the
# panel's ... menu (set_voice).
VOICES = ("cedar", "coral", "sage", "verse", "ash", "ballad", "shimmer", "echo", "alloy")
ALL_VOICES = ("marin",) + VOICES  # what the panel offers
LIVE_SETTINGS = os.path.join(HOME, ".config", "zen-desktop", "live.json")
WINDOW_HOLD = 120  # seconds an agent keeps "using" a window after acting in it


# --- who they are -------------------------------------------------------------

def _hash(name):
    """Hermes Desktop's string hash (profile-color.ts), for the same hue."""
    value = 0
    for ch in name:  # charCodeAt (profile names are plain ASCII)
        value = (value * 31 + ord(ch)) & 0xFFFFFFFF
    return value


def _hsl_to_hex(h, s, l):
    s, l = s / 100, l / 100
    a = s * min(l, 1 - l)

    def f(n):
        k = (n + h / 30) % 12
        return l - a * max(-1, min(k - 3, 9 - k, 1))
    return "#{:02x}{:02x}{:02x}".format(*(round(255 * f(n)) for n in (0, 8, 4)))


def hermes_color(name):
    """The colour Hermes gives a profile (hsl(hash % 360, 68%, 58%))."""
    return _hsl_to_hex(_hash(name) % 360, 68, 58)


# soft, clearly different hues (Tailwind 300s), handed out in turn
PASTELS = ["#7dd3fc", "#fda4af", "#86efac", "#c4b5fd", "#fcd34d",
           "#fdba74", "#5eead4", "#f0abfc", "#d9f99d", "#a5b4fc"]


def pastel_color(slug, config=None):
    """The agent's pastel: kept in agents.json once given, so it never moves;
    a new agent gets the first one nobody has yet."""
    config = _config() if config is None else config
    given = config.setdefault("palette", {})
    if slug not in given:
        used = set(given.values())
        free = [c for c in PASTELS if c not in used]
        given[slug] = free[0] if free else PASTELS[len(given) % len(PASTELS)]
        try:
            _save_config(config)
        except OSError:
            pass
    return given[slug]


def _main_default_voice():
    """Atrium's voice before anyone picks one: live.json's, else marin."""
    try:
        with open(LIVE_SETTINGS) as file:
            voice = json.load(file).get("voice")
    except (OSError, ValueError, AttributeError):
        voice = None
    return voice if voice in ALL_VOICES else "marin"


def voice_of(slug, config=None):
    """The agent's voice: the one saved for it, else (first time) one given by
    name and saved, so it stays the same every time the agent is opened."""
    slug = slug_of(slug) or MAIN
    config = _config() if config is None else config
    saved = config.get("voices", {}).get(slug)
    if saved in ALL_VOICES:
        return saved
    if slug == MAIN:
        return _main_default_voice()  # not saved: follows live.json until picked
    voice = VOICES[_hash(slug) % len(VOICES)]
    config.setdefault("voices", {})[slug] = voice
    try:
        _save_config(config)
    except OSError:
        pass
    return voice


def set_voice(slug, voice):
    """Saves the voice the user picked for an agent (used by its calls and
    spoken replies from then on). Locked, so two panels can't lose a write."""
    slug = slug_of(slug) or MAIN
    if voice not in ALL_VOICES:
        raise ValueError(f"unknown voice {voice!r}")
    os.makedirs(os.path.dirname(CONFIG), exist_ok=True)
    with open(CONFIG + ".lock", "w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        config = _config()
        config.setdefault("voices", {})[slug] = voice
        _save_config(config)


def _config():
    try:
        with open(CONFIG) as file:
            return json.load(file)
    except (OSError, ValueError):
        return {}


def _save_config(config):
    os.makedirs(os.path.dirname(CONFIG), exist_ok=True)
    tmp = CONFIG + ".tmp"
    with open(tmp, "w") as file:
        json.dump(config, file, indent=1)
    os.replace(tmp, CONFIG)


def slug_of(name):
    return re.sub(r"[^a-z0-9]", "", (name or "").lower())


def profile_dir(slug):
    """Where a profile keeps its config, soul and conversations."""
    if slug == DEFAULT:
        return os.path.dirname(PROFILES_DIR)
    return os.path.join(PROFILES_DIR, slug)


def profiles():
    """Every Hermes profile that can be an agent (Atrium first)."""
    try:
        names = sorted(n for n in os.listdir(PROFILES_DIR)
                       if os.path.isdir(os.path.join(PROFILES_DIR, n)) and slug_of(n) == n)
    except OSError:
        names = []
    if os.path.isfile(os.path.join(profile_dir(DEFAULT), "config.yaml")):
        names = [DEFAULT] + names
    return [MAIN] + [n for n in names if n != MAIN]


def _description(slug):
    try:
        with open(os.path.join(profile_dir(slug), "profile.yaml")) as file:
            text = file.read()
    except OSError:
        return ""
    match = re.search(r"^description:\s*(.+?)(?=^\w+:|\Z)", text, re.S | re.M)
    if not match:
        return ""
    return " ".join(match.group(1).replace("'", "").replace('"', "").split())


def has_desktop(slug):
    """Whether the profile has the desktop tools (the zen MCP server)."""
    try:
        with open(os.path.join(profile_dir(slug), "config.yaml")) as file:
            return "zen-agent-mcp" in file.read()
    except OSError:
        return False


def info(slug):
    """Everything the panel, the voice and the bar need about one agent."""
    slug = slug_of(slug) or MAIN
    config = _config()
    main = slug == MAIN
    names = config.get("names", {})
    name = names.get(slug) or ("Atrium" if main else DEFAULT_NAMES.get(slug) or slug.capitalize())
    if main:
        color = "#fafafa"
    else:
        color = config.get("colors", {}).get(slug) or pastel_color(slug, config)
    voice = voice_of(slug, config)
    suffix = "" if main else f"-{slug}"
    return {
        "slug": slug, "name": name, "main": main, "color": color, "voice": voice,
        "role": _description(slug), "desktop": has_desktop(slug),
        "app_id": "dev.atrium.Atrium" if main else f"dev.atrium.Agent.{slug}",
        "socket": os.path.join(RUNTIME_DIR, f"zen-hermes{suffix}.sock"),
        "state_file": os.path.join(RUNTIME_DIR, f"zen-hermes{suffix}.state"),
        "busy_file": os.path.join(RUNTIME_DIR, f"zen-hermes{suffix}.busy"),
        "session_file": os.path.join(STATE_DIR, "hermes-session.json" if main
                                     else f"agent-{slug}-session.json"),
        "record": os.path.join(STATE_DIR, "atrium-record.jsonl" if main
                               else f"agent-{slug}-record.jsonl"),
        "view_setting": os.path.join(HOME, ".config", "zen-desktop",
                                     "hermes-view" if main else f"agent-{slug}-view"),
        "db": os.path.join(profile_dir(slug), "state.db"),
        "config": os.path.join(profile_dir(slug), "config.yaml"),
    }


def by_name(name):
    """The agent a display name or profile name means, or None."""
    wanted = slug_of(name)
    for slug in profiles():
        if wanted in (slug, slug_of(info(slug)["name"])):
            return slug
    return None


# --- open and closed --------------------------------------------------------------

def open_agents():
    """Agents to bring back at login (besides Atrium), in the order opened."""
    return [s for s in _config().get("open", []) if s != MAIN]


def _set_open(slug, is_open):
    config = _config()
    opened = [s for s in config.get("open", []) if s != slug]
    if is_open:
        opened.append(slug)
    config["open"] = opened
    _save_config(config)


def launch(slug, env=None):
    """Opens an agent's panel as an orb on the dock (or shows it if open)."""
    slug = slug_of(slug)
    if slug == MAIN:
        args = [PANEL, "--orb"]
    else:
        args = [PANEL, "--agent", slug, "--orb"]
        _set_open(slug, True)
    subprocess.Popen(args, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                     stderr=open(os.path.join(STATE_DIR, "zen-hermes.err"), "a"),
                     start_new_session=True)


def close(slug):
    """Closes an agent's panel (not Atrium's: that one is always there)."""
    slug = slug_of(slug)
    if slug == MAIN:
        return False
    _set_open(slug, False)
    a = info(slug)
    subprocess.run(["gdbus", "call", "--session", "--timeout", "2", "--dest", a["app_id"],
                    "--object-path", "/" + a["app_id"].replace(".", "/"),
                    "--method", "org.gtk.Actions.Activate", "quit", "[]", "{}"],
                   capture_output=True)
    board_remove(slug)
    return True


def create(name, role="", color=None):
    """A new agent: a Hermes profile cloned from Atrium (its tools, model,
    keys and what it knows about the user), with its own name and job."""
    slug = slug_of(name)
    if not slug or slug == "default":
        raise ValueError("Give the agent a name (letters and numbers)")
    if os.path.isdir(os.path.join(PROFILES_DIR, slug)):
        raise ValueError(f"There's already an agent or Hermes profile called {slug}")
    command = ["hermes", "profile", "create", slug, "--clone-from", MAIN, "--no-alias"]
    if role:
        command += ["--description", role]
    done = subprocess.run(command, capture_output=True, text=True, timeout=120)
    if done.returncode != 0 or not os.path.isdir(os.path.join(PROFILES_DIR, slug)):
        raise RuntimeError((done.stderr or done.stdout).strip().splitlines()[-1:] or
                           ["hermes profile create failed"])
    display = " ".join(name.split()) or slug.capitalize()
    soul = os.path.join(PROFILES_DIR, slug, "SOUL.md")
    try:
        with open(soul) as file:
            text = file.read()
    except OSError:
        text = ""
    first, _, rest = text.partition("\n")
    intro = (f"You are {display}, one of the AI agents on the user's spatial desktop, "
             f"working beside Atrium (the main agent) and any others they open. "
             + (f"Your job: {role.strip().rstrip('.')}. " if role else "")
             + "Other agents may be working at the same time: check the agents tool before "
             "taking over a window, stay out of windows another agent is using, and tell "
             "them (agents action=message) when your work overlaps theirs. You have your "
             "own memory.")
    with open(soul, "w") as file:
        file.write(intro + "\n" + rest)
    config = _config()
    config.setdefault("names", {})[slug] = display
    if color:
        config.setdefault("colors", {})[slug] = color
    _save_config(config)
    return slug


# --- the board ---------------------------------------------------------------------

def _locked(update):
    """Read-modify-write the board under a lock; returns the new board."""
    os.makedirs(RUNTIME_DIR, exist_ok=True)
    with open(BOARD + ".lock", "w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        try:
            with open(BOARD) as file:
                board = json.load(file)
        except (OSError, ValueError):
            board = {}
        update(board)
        tmp = BOARD + ".tmp"
        with open(tmp, "w") as file:
            json.dump(board, file)
        os.replace(tmp, BOARD)
    return board


def _alive(pid):
    try:
        os.kill(int(pid), 0)
        return True
    except (OSError, ValueError, TypeError):
        return False


def board():
    """{slug: {name, color, status, task, since, windows: {id: ts}, pid}} of
    the agents whose panels are running."""
    try:
        with open(BOARD) as file:
            entries = json.load(file)
    except (OSError, ValueError):
        return {}
    return {slug: e for slug, e in entries.items() if _alive(e.get("pid"))}


def board_update(slug, **fields):
    a = info(slug)

    def update(b):
        entry = b.setdefault(a["slug"], {"windows": {}})
        entry.update(name=a["name"], color=a["color"], pid=fields.pop("pid", os.getpid()),
                     **fields)
        if fields.get("status") == "working" and "since" not in fields:
            entry["since"] = time.time()
        if fields.get("status") == "idle":
            entry["task"] = ""
    _locked(update)


def board_remove(slug):
    _locked(lambda b: b.pop(slug_of(slug), None))


def note_window(by, window_id):
    """An agent acted in a window: it's using it for a while."""
    slug = by_name(by or "") if by else None
    if slug is None or window_id is None:
        return

    def update(b):
        entry = b.get(slug)
        if entry is not None:
            entry.setdefault("windows", {})[str(window_id)] = time.time()
    _locked(update)


def using_window(window_id, besides=None):
    """The name of another working agent using that window now, or None."""
    me = by_name(besides or "") if besides else None
    now = time.time()
    for slug, entry in board().items():
        if slug == me or entry.get("status") != "working":
            continue
        if now - entry.get("windows", {}).get(str(window_id), 0) < WINDOW_HOLD:
            return entry.get("name", slug)
    return None


def post(sender, text, to=None):
    """A message on the board, to one agent or (to=None) all of them."""
    entry = {"ts": time.time(), "from": sender, "to": to, "text": " ".join(str(text).split())[:600]}
    with open(MESSAGES, "a") as file:
        file.write(json.dumps(entry) + "\n")
    return entry


def messages(since=0, for_slug=None):
    out = []
    try:
        with open(MESSAGES) as file:
            for line in file:
                try:
                    m = json.loads(line)
                except ValueError:
                    continue
                if m["ts"] <= since:
                    continue
                if for_slug is not None:
                    to = slug_of(m.get("to") or "")
                    me = info(for_slug)
                    if to and to not in (me["slug"], slug_of(me["name"])):
                        continue
                    if slug_of(m.get("from")) in (me["slug"], slug_of(me["name"])):
                        continue
                out.append(m)
    except OSError:
        pass
    return out


def describe_others(slug, window_titles=None):
    """One line about the other open agents, for the start of a request."""
    me = slug_of(slug)
    now = time.time()
    parts = []
    for other, entry in board().items():
        if other == me:
            continue
        text = entry.get("name", other)
        if entry.get("status") == "working":
            text += f" is working on “{(entry.get('task') or 'something')[:80]}”"
            using = [w for w, ts in entry.get("windows", {}).items() if now - ts < WINDOW_HOLD]
            if using:
                titles = window_titles or {}
                text += " using " + ", ".join(
                    f"window {w}" + (f" ({titles[w][:30]})" if w in titles else "") for w in using)
        else:
            text += " is free"
        parts.append(text)
    return "; ".join(parts)
