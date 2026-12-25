#pragma once

#include <cglm/types.h>
#include <stdbool.h>
#include <stdint.h>
#include <wayland-server-core.h>

/**
 * The lock screen. Locking conceals every window (not drawn, not hit, no
 * keyboard), turns desktop shortcuts and controller buttons off, and leaves
 * the room with one panel in front of the user: the lock app (app id
 * ZNS_LOCK_APP_ID, ~/.config/zen-desktop/hooks/lock-screen starts it), which
 * checks the password and unlocks.
 *
 * Locks on Super+L, the FIFO ("screen-lock on|off"), and after
 * `idle_minutes` with no keys, pointer, controller buttons or head movement
 * ("idle-lock MINUTES", 0 never; not while a theatre screen plays). While
 * locked, $XDG_RUNTIME_DIR/zen-locked exists: started again after a crash,
 * Zen is locked. A panel that is gone, or doesn't open, is started again;
 * without one a sign says "Locked". Nothing but the panel's word opens it, or
 * that word from a terminal elsewhere: echo screen-lock off > zen-control.
 */

#define ZNS_LOCK_APP_ID "dev.atrium.Lock"

struct zn_shell;
struct zna_frame;
struct zns_view;
struct zn_view;

struct zns_lock {
  struct zns_view *panel;  // nullable: the lock app's window

  // had the keyboard before locking: gets it back after
  struct zn_view *focus_before;  // nullable
  struct wl_listener focus_before_destroy_listener;

  struct wl_event_source *idle_timer;
  int idle_minutes;  // 0: never

  // locked without a panel: starts it (again)
  struct wl_event_source *respawn_timer;
  int64_t missing_since_msec;
  struct zna_frame *sign;  // nullable: "Locked"
  vec3 sign_center;
};

void zns_lock_init(struct zn_shell *shell, struct wl_event_loop *loop);

void zns_lock_fini(struct zn_shell *shell);

bool zns_lock_is_panel(struct zn_view *view);

void zns_lock_set(struct zn_shell *shell, bool locked);

void zns_lock_set_idle_minutes(struct zn_shell *shell, int minutes);

/** A window opened: the lock panel is placed and focused; others, while
 * locked, are concealed. */
void zns_lock_handle_new_view(struct zn_shell *shell, struct zns_view *view);

void zns_lock_handle_view_destroy(struct zn_shell *shell, struct zns_view *view);

/** The panel stays in sight: turned away from it, it glides back in front. */
void zns_lock_follow_head(struct zn_shell *shell);

void zns_lock_setup_keybindings(struct zn_shell *shell);
