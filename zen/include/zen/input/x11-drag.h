#pragma once

#include <stdbool.h>
#include <wlr/xwayland.h>
#include <xcb/xcb.h>

struct wlr_xwm;

/** What is dragged out of an X11 window arrives in the windows of Wayland apps.
 * (wlroots 0.15 knows only the other way.) */
void zn_x11_drag_init(struct wlr_xwayland *xwayland);

/** @return true if the event was for this only */
bool zn_x11_drag_handle_event(struct wlr_xwm *xwm, xcb_generic_event_t *event);
