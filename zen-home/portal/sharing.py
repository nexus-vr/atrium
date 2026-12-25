"""Who sees or records what: $XDG_RUNTIME_DIR/zen-sharing.json, a list the bar
shows as signs. An entry: kind (share, record, remote or input), who, what, window,
since, stop (the word for zen-shell that ends it), pid (of whoever does it) and
signal (what that process ends it on)."""
import fcntl
import json
import os
import signal
import time

PATH = os.path.join(os.environ.get("XDG_RUNTIME_DIR", f"/run/user/{os.getuid()}"),
                    "zen-sharing.json")


def read():
    try:
        with open(PATH) as file:
            return json.load(file)
    except (OSError, ValueError):
        return []


def _change(edit):
    with open(PATH + ".lock", "w") as lock:  # one writer at a time
        fcntl.flock(lock, fcntl.LOCK_EX)
        with open(PATH + ".tmp", "w") as file:
            json.dump(edit(read()), file)
        os.replace(PATH + ".tmp", PATH)


def add(kind, what, who="", window=0, ends_on=signal.SIGTERM):
    pid = os.getpid()
    entry = {"kind": kind, "who": who, "what": what, "window": window,
             "since": int(time.time()), "stop": f"stop-sharing:{pid}", "pid": pid,
             "signal": ends_on}
    _change(lambda entries: [e for e in entries if e["pid"] != pid] + [entry])


def remove(pid=None):
    pid = pid or os.getpid()
    _change(lambda entries: [e for e in entries if e["pid"] != pid])
