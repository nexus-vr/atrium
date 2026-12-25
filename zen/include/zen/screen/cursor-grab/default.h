#pragma once

#include "zen/cursor.h"

struct wlr_surface;
struct zn_view;

struct zn_default_cursor_grab {
  struct zn_cursor_grab base;
};

struct zn_default_cursor_grab *zn_default_cursor_grab_create(void);

void zn_default_cursor_grab_destroy(struct zn_default_cursor_grab *self);

/** The pointer is on this surface now, of view (nullable). An app's open menu
 * stays open if that is a window that only types into it. */
void zn_cursor_grab_send_enter(
    struct zn_view *view, struct wlr_surface *surface, double x, double y);
