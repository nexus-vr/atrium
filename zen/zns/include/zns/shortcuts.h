#pragma once

#include <wayland-server-core.h>

struct zn_shell;

/**
 * Keyboard shortcuts the desktop service chose (zen-home/shell/zen-keys: it
 * reads GNOME's keybinding settings, custom ones too), from
 * $XDG_RUNTIME_DIR/zen-shortcuts, one per line:
 *
 *   REPEAT MODIFIERS KEYSYM COMMAND...
 *
 * REPEAT 1: runs again while held (volume). 2: the hook gets WORD:up, too, when
 * the key is let go (push to talk). MODIFIERS: wlroots' bit mask.
 * KEYSYM: the key's unshifted meaning, a number. COMMAND: a line for the
 * control pipe (window-list.h), or !WORD: the "shortcut" hook gets WORD.
 * Read at start and on "shortcuts reload"; they win over the built-in ones.
 */
struct zns_shortcuts {
  struct wl_list list;  // zns_shortcut::link
  struct wl_event_source *repeat_timer;
  struct zns_shortcut *repeating;  // nullable
  struct zns_shortcut *held;       // nullable: tells when it is let go
  uint32_t held_key;
  struct wl_listener key_released_listener;
};

void zns_shortcuts_init(struct zn_shell *shell);

void zns_shortcuts_fini(struct zn_shell *shell);

void zns_shortcuts_reload(struct zn_shell *shell);
