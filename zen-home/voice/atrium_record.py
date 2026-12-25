"""One record of what's said with Atrium: typed, spoken or in a live call,
by the user and by Atrium, each line tagged with its conversation. The panel
writes requests and answers; the voice service writes what's said in calls.
History, the next call and Atrium's next request all read it.

Plain Python (no extra packages): the panel and the voice service both use it."""

import json
import os
import sys
import time

STATE_DIR = os.path.expanduser("~/.local/state/zen")
RECORD = os.path.join(STATE_DIR, "atrium-record.jsonl")
OLD_VOICE_LOG = os.path.join(STATE_DIR, "atrium-voice.jsonl")  # calls, before the record
SESSION_FILE = os.path.join(STATE_DIR, "hermes-session.json")
# Other agents (zen-home/agents) keep their own record and conversation
# file: pass agent="<name>" (None or "atrium": Atrium's, above).


def _paths(agent):
    if not agent or agent == "atrium":
        return RECORD, SESSION_FILE
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.realpath(__file__))),
                                    "agents"))
    import agents  # noqa: E402
    a = agents.info(agent)
    return a["record"], a["session_file"]


def _migrate():
    """The call log from before becomes the start of the record."""
    if os.path.exists(OLD_VOICE_LOG) and not os.path.exists(RECORD):
        try:
            with open(OLD_VOICE_LOG) as old, open(RECORD, "w") as new:
                for line in old:
                    try:
                        entry = json.loads(line)
                    except ValueError:
                        continue
                    entry.setdefault("via", "call")
                    new.write(json.dumps(entry) + "\n")
            os.rename(OLD_VOICE_LOG, OLD_VOICE_LOG + ".migrated")
        except OSError:
            pass


def current_conversation(agent=None):
    try:
        with open(_paths(agent)[1]) as file:
            return json.load(file).get("name")
    except (OSError, ValueError):
        return None


def add(role, text, via, conversation=None, agent=None):
    """role: user | assistant; via: typed | spoken | call | atrium."""
    conversation = conversation or current_conversation(agent)
    text = (text or "").strip()
    if not conversation or not text:
        return
    _migrate()
    try:
        os.makedirs(STATE_DIR, exist_ok=True)
        with open(_paths(agent)[0], "a") as file:
            file.write(json.dumps({"session": conversation, "ts": time.time(), "role": role,
                                   "text": text, "via": via}) + "\n")
    except OSError:
        pass


def entries(conversation=None, agent=None):
    """[{session, ts, role, text, via}] in order; one conversation's, or all."""
    _migrate()
    out = []
    try:
        with open(_paths(agent)[0]) as file:
            for line in file:
                try:
                    entry = json.loads(line)
                except ValueError:
                    continue
                if entry.get("text") and (conversation is None or entry.get("session") == conversation):
                    out.append(entry)
    except OSError:
        pass
    return out
