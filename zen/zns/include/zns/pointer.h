#pragma once

#include <wayland-server-core.h>

struct zn_shell;

/**
 * What the pointer is on (a window, a menu, a tooltip) goes away under a ray
 * that stands still: its app is told that the pointer has left, so that it
 * hears of it anew when it comes back; and what is there now that it has come.
 */
struct zns_pointer {
  struct wl_listener focus_change_listener;
  struct wl_listener unmap_listener;  // of what it is on
  struct wl_event_source *idle;       // nullable: once that is gone
};

void zns_pointer_init(struct zn_shell *shell);

void zns_pointer_fini(struct zn_shell *shell);
