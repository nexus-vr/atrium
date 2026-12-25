"""The lock, beside Super+L: whether the desktop starts locked, and going to another user."""
import os

import users
from bus import forbidden
from common import control, notify

AT_LOGIN = os.path.join(os.environ.get("XDG_CONFIG_HOME") or os.path.expanduser("~/.config"),
                        "zen-desktop", "lock-at-login")  # hooks/session-start looks for it


def at_login(how):
    """on, off or toggle"""
    if how == "on" or how == "toggle" and not os.path.exists(AT_LOGIN):
        os.makedirs(os.path.dirname(AT_LOGIN), exist_ok=True)
        open(AT_LOGIN, "w").close()
    elif os.path.exists(AT_LOGIN):
        os.remove(AT_LOGIN)


def switch():
    if forbidden("user-switching"):
        return
    control("screen-lock on")
    users.switch(lambda why: notify("Couldn't switch user", why, "system-users-symbolic"))


def start(_shell):
    pass


WORDS = {"switch-user": switch, "lock-at-login": at_login}
