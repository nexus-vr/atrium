#pragma once

#include <stdbool.h>
#include <wayland-server-core.h>

struct wlr_pointer;

/**
 * Fingers on a touchpad. Three of them sideways change the workspace, up opens
 * the overview, down closes it. All else is for the app under the pointer: two
 * fingers zoom.
 */
struct zn_gestures {
  uint32_t swipe_fingers;
  double swipe_x, swipe_y;  // so far; three fingers only
  bool swipe_done;

  struct wl_listener swipe_begin_listener;
  struct wl_listener swipe_update_listener;
  struct wl_listener swipe_end_listener;
  struct wl_listener pinch_begin_listener;
  struct wl_listener pinch_update_listener;
  struct wl_listener pinch_end_listener;
  struct wl_listener hold_begin_listener;
  struct wl_listener hold_end_listener;
};

void zn_gestures_init(struct zn_gestures *self, struct wlr_pointer *pointer);

void zn_gestures_fini(struct zn_gestures *self);

/** What apps need to hear of them. */
void zn_gestures_create_global(struct wl_display *display);
