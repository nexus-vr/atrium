#pragma once

#include <stdbool.h>
#include <wayland-server-core.h>
#include <wlr/types/wlr_seat.h>
#include <xkbcommon/xkbcommon.h>

#include "overview.h"

#define ZNS_SWITCHER_TYPED_MAX 64

/**
 * The keyboard's side of the overview: Alt+Tab, Super+Tab and the key above
 * Tab open it and go through it while Alt or Super is held; arrows, Enter and
 * Escape, with or without them. Something typed in it is for the launcher: it
 * opens, and gets what was typed until then.
 */
struct zns_switcher {
  struct wlr_seat_keyboard_grab keys;  // no app gets keys meanwhile
  uint32_t held;     // Alt or Super, if it is open for as long as that is held
  xkb_keysym_t typed[ZNS_SWITCHER_TYPED_MAX];  // waiting for the launcher
  int typed_count;
  bool searching;    // the launcher is on its way
  struct wl_event_source *search_timer;  // ... or it isn't

  struct wl_listener modifiers_listener;
};

void zns_switcher_setup_keybindings(struct zn_shell *shell);

void zns_switcher_fini(struct zn_shell *shell);

/** The next window (1) or the previous one (-1) of a mode that is open while
 * Alt or Super is held; opens it first. False if neither is held. */
bool zns_switcher_go(
    struct zn_shell *shell, enum zns_overview_mode mode, int step);

/** The window used before this one, at once. */
void zns_switcher_go_back(struct zn_shell *shell);

/** A shortcut's key: true if it means something else while the overview is
 * open (Alt+Escape, Super and an arrow). */
bool zns_switcher_take_shortcut(struct zn_shell *shell, uint32_t key);

/** The overview has opened or closed: the keys are ours, or the app's. */
void zns_switcher_handle_open(struct zn_shell *shell);
void zns_switcher_handle_closed(struct zn_shell *shell);

/** The launcher opens (the overview closes), and gets what is typed from now
 * on. */
void zns_switcher_search(struct zn_shell *shell);

/** The launcher is there, with the keyboard. */
void zns_switcher_handle_launcher(struct zn_shell *shell);
