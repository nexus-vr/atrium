#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <wayland-server-core.h>

struct wlr_xwayland_surface;
struct zn_view;
struct zn_view_child;

/**
 * An X11 window (through Xwayland). An ordinary window becomes a zn_view
 * like any Wayland app's, floating in the room. An override-redirect one
 * (a menu, tooltip, dropdown) has no frame of its own: it is drawn as a
 * child of the X window it belongs to, at the same offset X gave it.
 */
struct zn_xwayland_view {
  struct wlr_xwayland_surface *xsurface;  // nonnull

  struct zn_view *view;  // a mapped ordinary window, else null

  // override-redirect only: the window it is drawn with, and its child there
  struct zn_xwayland_view *owner;    // nullable
  struct zn_view_child *view_child;  // nullable

  uint32_t serial;  // X has none; counts our configures so Zen sees them land
  bool urgent;      // the app wants the user to look
  bool ping_lost;   // it hasn't answered for so long that wlroots gave up

  struct wl_list link;  // zn_xwayland_view_list

  struct wl_listener destroy_listener;
  struct wl_listener map_listener;
  struct wl_listener unmap_listener;
  struct wl_listener request_configure_listener;
  struct wl_listener request_move_listener;
  struct wl_listener request_resize_listener;
  struct wl_listener request_maximize_listener;
  struct wl_listener request_fullscreen_listener;
  struct wl_listener request_activate_listener;
  struct wl_listener request_minimize_listener;
  struct wl_listener set_hints_listener;
  struct wl_listener ping_timeout_listener;
};

/** For an X11 window: true, with its process and X window id. */
bool zn_xwayland_view_get_x11(struct zn_view *view, int *pid, uint32_t *xid);

/** An X11 dialog that has to be answered before its window goes on. */
bool zn_xwayland_view_is_modal(struct zn_view *view);

/** An X11 window that has just one size. */
bool zn_xwayland_view_has_fixed_size(struct zn_view *view);

/** False for an X11 window that never wants the keyboard (a clock)... */
bool zn_xwayland_view_takes_keyboard(struct zn_view *view);

/** ... or not when it opens: a splash screen, a tool box, a notice. */
bool zn_xwayland_view_wants_focus(struct zn_view *view);

/** Tells an X11 app that its window is minimized, or no longer. */
void zn_xwayland_view_set_minimized(struct zn_view *view, bool minimized);

/** Asks an X11 app whether it is still there; whether it has yet to answer. */
void zn_xwayland_view_ping(struct zn_view *view);
bool zn_xwayland_view_is_pinged(struct zn_view *view);

struct zn_xwayland_view *zn_xwayland_view_create(
    struct wlr_xwayland_surface *xsurface);
