#pragma once

#include <cglm/types.h>
#include <stdbool.h>
#include <wayland-server-core.h>
#include <wlr/types/wlr_seat.h>

#include "desktop.h"
#include "resize.h"

struct zn_shell;
struct zns_view;

/**
 * Moving and resizing a window by the arrow keys or the controller's stick
 * (GNOME's Alt+F7 and Alt+F8, "Move" and "Resize" in a window's menu). They
 * move it around the user, up and down, Page Up and Page Down away from them
 * and nearer; or they move its right and lower edge. Ctrl: only a little.
 * Enter or a press of the trigger keeps it so, Escape undoes it.
 */
struct zns_arrows {
  struct zns_view *view;  // nullable: none is moved or resized
  bool resizes;
  struct zns_resize resize;
  vec2 moved;  // the edges, since it began

  // where it was
  enum zns_snap where;
  bool tiled;
  vec3 center;
  versor rotation;
  float pixel_per_meter;

  struct wlr_seat_keyboard_grab keys;
  struct wl_event_source *repeat_timer;
  uint32_t repeating;  // the key that is held, 0 none
};

void zns_arrows_start(
    struct zn_shell *shell, struct zns_view *view, bool resize);

/** The stick goes on sideways or down, that many scrolled pixels. */
void zns_arrows_push(struct zn_shell *shell, float x, float y);

/** Where it is now it stays, or it goes back to where it was. */
void zns_arrows_end(struct zn_shell *shell, bool keep);

/** The window is going away. */
void zns_arrows_forget(struct zn_shell *shell, struct zns_view *view);

void zns_arrows_fini(struct zn_shell *shell);

/** One place aside, by its own width or height (Super+Shift+arrows): x 1 is
 * right, y 1 up. */
void zns_arrows_step_aside(
    struct zn_shell *shell, struct zns_view *view, int x, int y);
