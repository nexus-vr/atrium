#pragma once

#include <stdbool.h>

struct wlr_surface;

/** The bell of a terminal or another app (zen/protocols/bell.c). */

/** @param surface whose window it is; NULL: the one that has the keyboard */
void zn_bell_ring(struct wlr_surface *surface);

/** GNOME's setting visual-bell: the window lights up. */
void zn_bell_set_visual(bool on);
