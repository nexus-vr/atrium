"""A pointer and a keyboard that go from one computer to another, by libeis: whoever has the other
end (`other_end`, a file descriptor) uses libei."""
import ctypes
import os

from gi.repository import GLib


class Thing(ctypes.c_void_p):
    """A pointer that stays one; plain c_void_p comes back as a number."""


lib = ctypes.CDLL("libeis.so.1")
for name in ("eis_new", "eis_get_event", "eis_event_get_client", "eis_event_get_seat",
             "eis_client_new_seat", "eis_seat_new_device", "eis_device_new_region",
             "eis_device_new_keymap"):
    getattr(lib, name).restype = Thing
for name in ("eis_event_pointer_get_absolute_x", "eis_event_pointer_get_absolute_y",
             "eis_event_scroll_get_dy"):
    getattr(lib, name).restype = ctypes.c_double
for name in ("eis_client_is_sender", "eis_event_button_get_is_press",
             "eis_event_keyboard_get_key_is_press", "eis_event_seat_has_capability"):
    getattr(lib, name).restype = ctypes.c_bool

CONNECT, GONE, BIND, MOVED, BUTTON, SCROLL, STEPS, KEY = 1, 2, 3, 400, 500, 600, 603, 700
MOVES, POINTS, KEYBOARD, SCROLLS, BUTTONS = 1, 2, 4, 16, 32


class End:
    """Our end: one pointer that can do POINTER, and a keyboard with `keymap`. The other end gets no
    answer before listen()."""
    SENDS, POINTER = True, ()  # whether the other end sends, or we do

    def __init__(self, keymap):
        self.keymap, self.pointer, self.keyboard = keymap + b"\0", None, None
        self.eis = lib.eis_new(None)
        lib.eis_setup_backend_fd(self.eis)
        self.other_end = lib.eis_backend_fd_add_client(self.eis)
        self.watch = None

    def listen(self):
        self.watch = GLib.io_add_watch(lib.eis_get_fd(self.eis), GLib.PRIORITY_DEFAULT,
                                       GLib.IOCondition.IN, self._read)

    def close(self):
        if self.watch:
            GLib.source_remove(self.watch)
        for device in filter(None, (self.pointer, self.keyboard)):
            lib.eis_device_unref(device)
        lib.eis_unref(self.eis)

    def _read(self, *_):
        lib.eis_dispatch(self.eis)
        while event := lib.eis_get_event(self.eis):
            self._happened(lib.eis_event_get_type(event), event)
            lib.eis_event_unref(event)
        return True

    def _happened(self, kind, event):
        if kind == CONNECT:
            client = lib.eis_event_get_client(event)
            if lib.eis_client_is_sender(client) != self.SENDS:
                lib.eis_client_disconnect(client)
                return
            lib.eis_client_connect(client)
            seat = lib.eis_client_new_seat(client, b"Atrium")
            for can in (KEYBOARD, *self.POINTER):
                lib.eis_seat_configure_capability(seat, can)
            lib.eis_seat_add(seat)
            lib.eis_seat_unref(seat)
        elif kind == BIND:
            seat = lib.eis_event_get_seat(event)
            if not self.pointer and lib.eis_event_seat_has_capability(event, self.POINTER[0]):
                self.pointer = self._device(seat, b"pointer", *self.POINTER)
                self._about_pointer()
                self._add(self.pointer)
            if not self.keyboard and lib.eis_event_seat_has_capability(event, KEYBOARD):
                self.keyboard = self._device(seat, b"keyboard", KEYBOARD)
                file = os.memfd_create("keymap")
                os.write(file, self.keymap)
                os.lseek(file, 0, os.SEEK_SET)  # GNOME's server reads on from here
                keymap = lib.eis_device_new_keymap(self.keyboard, 1, file,
                                                   ctypes.c_size_t(len(self.keymap)))
                lib.eis_keymap_add(keymap)
                lib.eis_keymap_unref(keymap)
                os.close(file)
                self._add(self.keyboard)

    def _about_pointer(self):
        pass

    @staticmethod
    def _device(seat, name, *can):
        device = lib.eis_seat_new_device(seat)
        lib.eis_device_configure_name(device, name)
        for one in can:
            lib.eis_device_configure_capability(device, one)
        return device

    @staticmethod
    def _add(device):
        lib.eis_device_add(device)
        lib.eis_device_resume(device)


class FromThem(End):
    """What they do comes here. did(what, ...) is told: "at" X Y (of `size`), "button" CODE DOWN,
    "scroll" STEPS_DOWN, "key" CODE DOWN (codes as in linux/input-event-codes.h), "gone"."""
    POINTER = POINTS, SCROLLS, BUTTONS

    def __init__(self, keymap, size, mapping, did):
        super().__init__(keymap)
        self.size, self.mapping, self.did = size, mapping, did

    def _about_pointer(self):
        region = lib.eis_device_new_region(self.pointer)
        lib.eis_region_set_size(region, *self.size)
        lib.eis_region_set_mapping_id(region, self.mapping.encode())
        lib.eis_region_add(region)
        lib.eis_region_unref(region)

    def _happened(self, kind, event):
        if kind == MOVED:
            self.did("at", lib.eis_event_pointer_get_absolute_x(event),
                     lib.eis_event_pointer_get_absolute_y(event))
        elif kind == BUTTON:
            self.did("button", lib.eis_event_button_get_button(event),
                     lib.eis_event_button_get_is_press(event))
        elif kind == STEPS:
            self.did("scroll", lib.eis_event_scroll_get_discrete_dy(event) / 120)
        elif kind == SCROLL:
            self.did("scroll", lib.eis_event_scroll_get_dy(event) / 15)
        elif kind == KEY:
            self.did("key", lib.eis_event_keyboard_get_key(event),
                     lib.eis_event_keyboard_get_key_is_press(event))
        elif kind == GONE:
            self.did("gone")
        else:
            super()._happened(kind, event)


class ToThem(End):
    """What you do goes there, from start() to stop()."""
    SENDS, POINTER = False, (MOVES, SCROLLS, BUTTONS)

    def _both(self, what, *how):
        for device in filter(None, (self.pointer, self.keyboard)):
            getattr(lib, what)(device, *how)

    def start(self, number):
        self._both("eis_device_start_emulating", number)

    def stop(self):
        self._both("eis_device_stop_emulating")

    @staticmethod
    def _tell(device, what, *how):
        if device:
            getattr(lib, what)(device, *how)
            lib.eis_device_frame(device, ctypes.c_uint64(GLib.get_monotonic_time()))

    def move(self, x, y):
        self._tell(self.pointer, "eis_device_pointer_motion", ctypes.c_double(x),
                   ctypes.c_double(y))

    def button(self, code, down):
        self._tell(self.pointer, "eis_device_button_button", code, down)

    def scroll(self, x, y):
        """In steps of a wheel."""
        self._tell(self.pointer, "eis_device_scroll_discrete", round(120 * x), round(120 * y))

    def key(self, code, down):
        self._tell(self.keyboard, "eis_device_keyboard_key", code, down)
