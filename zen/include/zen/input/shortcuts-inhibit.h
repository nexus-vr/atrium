#pragma once

#include <stdbool.h>
#include <wayland-server-core.h>

struct zn_binding;

/**
 * Apps that want all keys, also those of the desktop's shortcuts: remote
 * desktops, virtual machines, Settings when you press a new shortcut. The
 * desktop service asks the user (hook "shortcut" with "all-keys:WINDOW", or
 * "all-keys:WINDOW x11") and answers with the control word "all-keys WINDOW
 * 0|1". An app has them only while its window has the keyboard, and Super+Escape
 * always ends it.
 */
void zn_shortcuts_inhibit_init(struct wl_display *display);

/** The window with the keyboard has all keys. */
bool zn_shortcuts_inhibit_is_active(void);

/** This shortcut doesn't count now. While an app has all keys only two do:
 * Super+Escape, which is one only then (it closes the window switcher, too),
 * and Ctrl+Alt+F1 to another console. */
bool zn_shortcuts_inhibit_skips(struct zn_binding *binding, bool active);

/** The answer, for all that this window asks. */
void zn_shortcuts_inhibit_allow(unsigned long window_id, bool allow);
