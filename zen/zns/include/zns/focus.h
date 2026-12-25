#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <wayland-server-core.h>

struct zn_shell;
struct zn_view;
struct zns_node;

/**
 * Who gets the keyboard, apart from what the user clicks.
 *
 * - A window that opens or calls while the user types into another app doesn't:
 *   it waits behind, and the bar says that it is ready ("attention" in
 *   zen-windows.json) until it is used.
 * - focus-mode sloppy or mouse: the window the ray is on. It stays behind
 *   others until it is clicked, or for a moment (auto-raise).
 */
struct zns_focus {
  int64_t typed_msec;   // the last key typed into the focused window...
  uint32_t serials[2];  // ... and the display's serials at the last two
  int64_t asked_msec;   // the last command by key: what opens then is wanted
  bool commanded;       // one was given since no key was held

  struct zn_view *lent;  // has it because the ray is on it (only compared)
  struct wl_event_source *raise_timer;
  struct wl_listener key_released_listener;
};

void zns_focus_init(struct zn_shell *shell);

void zns_focus_fini(struct zn_shell *shell);

/** A new window doesn't get the keyboard: the user started it a while ago and
 * types into another one since, or didn't start it and types right now. */
bool zns_focus_waits(struct zn_shell *shell, struct zn_view *view);

/** A shortcut was run. */
void zns_focus_note_command(struct zn_shell *shell);

/** The ray went to another thing in the room, or to none (NULL). */
void zns_focus_follow_ray(struct zn_shell *shell, struct zns_node *node);

/** The focused window only has the keyboard because the ray is on it. */
bool zns_focus_is_lent(struct zn_shell *shell);
