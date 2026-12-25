#pragma once

#include <stdint.h>
#include <wayland-server-core.h>

struct wlr_touch;
struct zn_board;

/**
 * A touchscreen: the PC's own monitor, while nobody wears the headset. Apps
 * that know fingers get them all, to scroll and zoom; for the others, and for
 * what the desktop draws, the first finger is the pointer.
 */
struct zn_touch {
  struct wl_listener down_listener;
  struct wl_listener motion_listener;
  struct wl_listener up_listener;
  struct wl_listener cancel_listener;
  struct wl_listener frame_listener;
};

struct zn_touch *zn_touch_create(struct wlr_touch *touch);

void zn_touch_destroy(struct zn_touch *self);

/** The monitor's board, and where this place on it (0 to 1) is. Nullable. */
struct zn_board *zn_touch_get_board(double *x, double *y);
