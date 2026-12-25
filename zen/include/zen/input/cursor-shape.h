#pragma once

#include <wayland-server-core.h>

/** wp_cursor_shape_v1: apps name the pointer they want ("text", "ew-resize"),
 * and it comes from the user's own theme in the user's own size. */
void zn_cursor_shape_manager_create(struct wl_display *display);
