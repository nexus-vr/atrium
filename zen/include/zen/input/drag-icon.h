#pragma once

#include <wayland-server-core.h>
#include <wlr/types/wlr_seat.h>

/** What you drag, at the end of the ray: the app's picture of it, and beside
 * the dot a sign for what happens if you let go there. */
struct zn_drag_icon {
  struct wlr_drag *drag;  // nullable
  struct wl_event_source *timer;

  struct wl_listener start_drag_listener;
  struct wl_listener drag_drop_listener;
  struct wl_listener drag_destroy_listener;
  struct wl_listener icon_destroy_listener;
  struct wl_listener icon_commit_listener;
};

struct zn_drag_icon *zn_drag_icon_create(
    struct wlr_seat *seat, struct wl_display *display);

void zn_drag_icon_destroy(struct zn_drag_icon *self);
