"""A keyboard of its own for Zen, with the layouts you use: press(CODE, DOWN), codes as in
linux/input-event-codes.h. By hand: Python has no Wayland, and this needs six requests."""
import ctypes
import mmap
import os
import socket
import struct
import time


class Thing(ctypes.c_void_p):
    """A pointer that stays one; plain c_void_p comes back as a number."""


xkb = ctypes.CDLL("libxkbcommon.so.0")
for name in ("xkb_context_new", "xkb_keymap_new_from_string", "xkb_state_new"):
    getattr(xkb, name).restype = Thing
# in the order they are asked for
DISPLAY, REGISTRY, DONE, SEAT, MANAGER, SEAT_KEYBOARD, KEYBOARD, DONE_AGAIN, OVER = range(1, 10)
HELD, NEXT_KEY, LOCKED, LAYOUT = 1, 2, 4, 1 << 7  # parts of the state


class Keyboard:
    def __init__(self):
        self.socket = socket.socket(socket.AF_UNIX)
        self.socket.connect(os.path.join(os.environ["XDG_RUNTIME_DIR"],
                                         os.environ["WAYLAND_DISPLAY"]))
        self.data, self.files, self.there, self.down = b"", [], {}, set()
        self._send(DISPLAY, 1, "I", REGISTRY)
        self._until_done(DONE)
        for kind, version, number in ((b"wl_seat", 3, SEAT),
                                      (b"zwp_virtual_keyboard_manager_v1", 1, MANAGER)):
            self._send(REGISTRY, 0, f"II{(len(kind) + 4) // 4 * 4}sII", self.there[kind],
                       len(kind) + 1, kind, version, number)
        self._send(SEAT, 1, "I", SEAT_KEYBOARD)
        self._send(MANAGER, 0, "II", SEAT, KEYBOARD)
        self._until_done(DONE_AGAIN)
        self._send(SEAT_KEYBOARD, 0, "")  # it has told the layouts
        file = self.files[-1]
        with mmap.mmap(file, self.size, prot=mmap.PROT_READ, flags=mmap.MAP_PRIVATE) as text:
            self.keymap = text[:].rstrip(b"\0")
        self._send(KEYBOARD, 0, "II", 1, self.size, file=file)
        for file in self.files:
            os.close(file)
        self.state = xkb.xkb_state_new(
            xkb.xkb_keymap_new_from_string(xkb.xkb_context_new(0), self.keymap, 1, 0))

    def _send(self, thing, request, kinds, *values, file=None):
        body = struct.pack("=" + kinds, *values)
        message = struct.pack("=II", thing, (8 + len(body)) << 16 | request) + body
        socket.send_fds(self.socket, [message], [] if file is None else [file])

    def _until_done(self, number):
        """Reads what there is (`there`), and the layouts (`files`), until Zen has said it all."""
        self._send(DISPLAY, 0, "I", number)
        while True:
            while len(self.data) < 8 or len(self.data) < self.data[6] + 256 * self.data[7]:
                data, files, *_ = socket.recv_fds(self.socket, 65536, 8)
                if not data:
                    raise OSError("Zen is gone")
                self.data += data
                self.files += files
            thing, what, size = struct.unpack_from("=IHH", self.data)
            body, self.data = self.data[8:size], self.data[size:]
            if thing == number:
                return
            if (thing, what) == (REGISTRY, 0):
                name, length = struct.unpack_from("=II", body)
                self.there[body[8:7 + length]] = name
            elif (thing, what) == (SEAT_KEYBOARD, 0):
                self.size = struct.unpack("=II", body)[1]

    def press(self, code, down):
        if down == (code in self.down):
            return
        (self.down.add if down else self.down.discard)(code)
        self._send(KEYBOARD, 1, "III", time.monotonic_ns() // 1000000 & 0xffffffff, code, down)
        xkb.xkb_state_update_key(self.state, code + 8, int(down))
        self._send(KEYBOARD, 2, "IIII", *(xkb.xkb_state_serialize_mods(self.state, part)
                                          for part in (HELD, NEXT_KEY, LOCKED)),
                   xkb.xkb_state_serialize_layout(self.state, LAYOUT))

    def close(self):
        try:
            for code in list(self.down):  # nothing stays pressed
                self.press(code, False)
            self.socket.settimeout(1)
            self._until_done(OVER)  # (Zen doesn't read what is still on the way at the end)
        except OSError:
            pass  # Zen is gone
        self.socket.close()
