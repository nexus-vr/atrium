#pragma once

#include <wayland-server-core.h>
#include <wlr/types/wlr_seat.h>

/**
 * What was copied stays when its app closes: text, a picture, a list of files.
 * It is kept in memory only, up to 10 MB, and never what a password manager
 * marks as such.
 */
struct zn_clipboard;

/** Somebody asks for an empty clipboard. An app that takes back what it copied
 * (a password, after a while) gets that. */
void zn_clipboard_empty(struct zn_clipboard *self);

struct zn_clipboard *zn_clipboard_create(
    struct wlr_seat *seat, struct wl_display *display);

void zn_clipboard_destroy(struct zn_clipboard *self);
