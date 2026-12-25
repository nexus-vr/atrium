"""Talks to zen-agentd, starting it when needed (no GTK/AT-SPI imports here,
so front ends start in milliseconds)."""

import json
import os
import socket
import subprocess
import sys
import time

RUNTIME_DIR = os.environ.get("XDG_RUNTIME_DIR", f"/run/user/{os.getuid()}")
SOCKET = os.path.join(RUNTIME_DIR, "zen-agent.sock")
DAEMON = os.path.join(os.path.dirname(os.path.realpath(__file__)), "zen-agentd")
SESSION_ENV = os.path.join(RUNTIME_DIR, "zen-session.env")


def session_env():
    """Zen's display and bus, so a daemon started from anywhere sees Zen."""
    env = dict(os.environ)
    try:
        with open(SESSION_ENV) as file:
            for line in file:
                if "=" in line:
                    key, value = line.strip().split("=", 1)
                    env[key] = value.strip("'\"")
    except OSError:
        pass
    return env


def start_daemon():
    os.makedirs(os.path.expanduser("~/.local/state/zen"), exist_ok=True)
    log = open(os.path.expanduser("~/.local/state/zen/zen-agentd.err"), "a")
    subprocess.Popen([DAEMON], env=session_env(), stdin=subprocess.DEVNULL,
                     stdout=log, stderr=log, start_new_session=True)


def who_is_calling():
    """Which AI is behind this process (shown with what it does): $ZEN_AGENT_BY,
    else Hermes or Claude when one of them is an ancestor process."""
    if os.environ.get("ZEN_AGENT_BY"):
        return os.environ["ZEN_AGENT_BY"]
    # a Hermes profile's MCP server: Hermes pins HERMES_HOME to that profile
    # (~/.hermes/profiles/<name>), and that profile is the agent
    home = os.environ.get("HERMES_HOME", "").rstrip("/")
    if "/profiles/" in home:
        profile = os.path.basename(home)
        try:
            sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(
                os.path.realpath(__file__))), "agents"))
            import agents
            return agents.info(profile)["name"]
        except Exception:  # noqa: BLE001
            return profile.capitalize()
    pid = os.getppid()
    for _ in range(8):
        try:
            with open(f"/proc/{pid}/cmdline", "rb") as file:
                argv = file.read().split(b"\0")
            with open(f"/proc/{pid}/stat") as file:
                parent = int(file.read().rsplit(")", 1)[1].split()[1])
        except (OSError, ValueError, IndexError):
            return None
        # the program, not its arguments: a shell running "gdbus ... dev.atrium.Atrium"
        # isn't Hermes
        program = argv[0].decode(errors="replace").lower()
        script = argv[1].decode(errors="replace").lower() if len(argv) > 1 else ""
        if script.startswith("-"):
            script = ""
        if any("hermes" in part and "zen-hermes" not in part for part in (program, script)):
            # an agent: `hermes -p <profile> ...` is that agent (Atrium by default)
            args = [a.decode(errors="replace") for a in argv]
            if "-p" in args[:-1]:
                profile = args[args.index("-p") + 1]
                try:
                    sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(
                        os.path.realpath(__file__))), "agents"))
                    import agents
                    return agents.info(profile)["name"]
                except Exception:  # noqa: BLE001
                    return profile.capitalize()
            return "Hermes"
        if "claude" in (os.path.basename(program), os.path.basename(script)):
            return "Claude"
        if parent <= 1:
            return None
        pid = parent
    return None


class Client:
    def __init__(self, timeout=120, by=None):
        self.timeout = timeout
        self.by = by if by is not None else who_is_calling()
        self.sock = None
        self.file = None

    def connect(self):
        for attempt in range(60):
            try:
                sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                sock.settimeout(self.timeout)
                sock.connect(SOCKET)
                self.sock = sock
                self.file = sock.makefile("rwb")
                return
            except OSError:
                if attempt == 0:
                    start_daemon()
                time.sleep(0.1)
        raise ConnectionError("zen-agentd did not start; see ~/.local/state/zen/zen-agentd.err")

    def call(self, method, params=None):
        if self.sock is None:
            self.connect()
        message = {"method": method, "params": params or {}}
        if self.by:
            message["by"] = self.by
        request = (json.dumps(message) + "\n").encode()
        try:
            self.file.write(request)
            self.file.flush()
        except OSError:
            # the daemon restarted since the last call: the request never left,
            # so sending it again on a new connection is safe
            self.connect()
            self.file.write(request)
            self.file.flush()
        try:
            line = self.file.readline()
        except OSError:
            self.sock = None
            raise
        if not line:
            self.sock = None
            raise ConnectionError("zen-agentd closed the connection")
        return json.loads(line)
