#pragma once

#include <stdbool.h>
#include <wayland-server-core.h>

struct wlr_event_keyboard_key;
struct wlr_keyboard;

/**
 * What Orca asks of a desktop: org.freedesktop.a11y.Manager on the session's
 * D-Bus, as in GNOME. It hears which keys are typed and has some for itself,
 * such as Insert or Caps Lock with another; and it can ask what the pointer is
 * on, to read it out. Only the owner of the name org.gnome.Orca.KeyboardMonitor
 * is answered, and nothing is told while the screen is locked.
 */
void zn_screen_reader_init(struct wl_display *display);

/** The pointer has moved. */
void zn_screen_reader_note_motion(void);

/** Tells it. True if the key is one of its own: then it is for nobody else. */
bool zn_screen_reader_take_key(
    struct wlr_keyboard *keyboard, struct wlr_event_keyboard_key *event);
