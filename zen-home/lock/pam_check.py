"""Check the user's password with PAM (the system's own login check).

The service name "atrium-lock" has no file in /etc/pam.d, so PAM uses
"other", which on Ubuntu is common-auth: pam_unix, whose setuid helper lets an
ordinary process check its own user's password. Nothing is stored or logged.
"""

import ctypes
import ctypes.util
import getpass
import os
import socket
import struct

PAM_PROMPT_ECHO_OFF = 1
PAM_PROMPT_ECHO_ON = 2
PAM_SUCCESS = 0
SERVICE = b"atrium-lock"


class PamMessage(ctypes.Structure):
    _fields_ = [("msg_style", ctypes.c_int), ("msg", ctypes.c_char_p)]


class PamResponse(ctypes.Structure):
    _fields_ = [("resp", ctypes.c_void_p), ("resp_retcode", ctypes.c_int)]


CONV_FUNC = ctypes.CFUNCTYPE(
    ctypes.c_int,
    ctypes.c_int,
    ctypes.POINTER(ctypes.POINTER(PamMessage)),
    ctypes.POINTER(ctypes.POINTER(PamResponse)),
    ctypes.c_void_p,
)


class PamConv(ctypes.Structure):
    _fields_ = [("conv", CONV_FUNC), ("appdata_ptr", ctypes.c_void_p)]


_pam = ctypes.CDLL(ctypes.util.find_library("pam") or "libpam.so.0")
_libc = ctypes.CDLL(ctypes.util.find_library("c") or "libc.so.6")
_libc.calloc.restype = ctypes.c_void_p
_libc.calloc.argtypes = [ctypes.c_size_t, ctypes.c_size_t]
_libc.strdup.restype = ctypes.c_void_p
_libc.strdup.argtypes = [ctypes.c_char_p]
_pam.pam_start.argtypes = [
    ctypes.c_char_p, ctypes.c_char_p, ctypes.POINTER(PamConv),
    ctypes.POINTER(ctypes.c_void_p)]
_pam.pam_authenticate.argtypes = [ctypes.c_void_p, ctypes.c_int]
_pam.pam_end.argtypes = [ctypes.c_void_p, ctypes.c_int]


def check(password, user=None):
    """True if `password` is the user's login password."""
    user = (user or getpass.getuser()).encode()
    secret = password.encode()

    @CONV_FUNC
    def conversation(count, messages, response, _data):
        # PAM frees the answers itself, so they're made with the C allocator
        answers = _libc.calloc(count, ctypes.sizeof(PamResponse))
        if not answers:
            return 5  # PAM_BUF_ERR
        array = ctypes.cast(answers, ctypes.POINTER(PamResponse))
        for i in range(count):
            style = messages[i].contents.msg_style
            if style in (PAM_PROMPT_ECHO_OFF, PAM_PROMPT_ECHO_ON):
                array[i].resp = _libc.strdup(secret)
        response[0] = array
        return PAM_SUCCESS

    handle = ctypes.c_void_p()
    conv = PamConv(conversation, None)
    if _pam.pam_start(SERVICE, user, ctypes.byref(conv),
                      ctypes.byref(handle)) != PAM_SUCCESS:
        return False
    try:
        return _pam.pam_authenticate(handle, 0) == PAM_SUCCESS
    finally:
        _pam.pam_end(handle, 0)


def open_keyring(password):
    """Opens the login keyring with it, as GNOME's lock screen does: after an automatic login it
    is still closed. It goes straight to the keyring, on the socket that PAM's module uses."""
    secret = password.encode()
    try:
        with socket.socket(socket.AF_UNIX) as keyring:
            keyring.settimeout(2)
            keyring.connect(os.path.join(os.environ["XDG_RUNTIME_DIR"], "keyring", "control"))
            keyring.sendall(b"\0" + struct.pack(">III", 12 + len(secret), 1, len(secret)) + secret)
            keyring.recv(8)
    except (OSError, KeyError):
        pass  # no keyring, or it has another password: it asks when it is needed
