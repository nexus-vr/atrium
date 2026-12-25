#pragma once

#include <wayland-server-core.h>

/**
 * Lets other programs see and pick the open windows, so the top bar can
 * show running apps.
 *
 * Publishes $XDG_RUNTIME_DIR/zen-windows.json whenever the windows or the
 * focus change, one entry per window:
 *   {"id": 7, "app_id": "org.gnome.Nautilus", "focused": true}
 *
 * Reads commands, one per line, from the FIFO $XDG_RUNTIME_DIR/zen-control:
 *   focus <id>   focus the window; it comes over if it is out of view
 *   front <id>   ... and in front of the user, wherever it is
 *   close <id>   ask the window to close
 * New ones go into the tables of zns/verbs.h.
 */
struct zns_window_list;
struct zns_view;

struct zns_window_list *zns_window_list_create(struct wl_event_loop *loop);

/** The window with this id, as in zen-windows.json; NULL if there is none. */
struct zns_view *zns_window_list_find(unsigned long id);

/** Gives it the keyboard; it comes over if the user can't see it (one in the
 * grid, pinned, or in view stays where it is). */
void zns_window_list_show(struct zns_view *view);

/** Writes the files now, if anything changed, not only within 0.3 s. */
void zns_window_list_publish(struct zns_window_list *self);

/** Runs a control line, as if written to the FIFO (keyboard shortcuts do). */
void zns_window_list_command(struct zns_window_list *self, const char *line);

void zns_window_list_destroy(struct zns_window_list *self);
