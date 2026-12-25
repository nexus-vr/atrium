#pragma once

#include <stdbool.h>

struct zn_view;

/** The app says this dialog has to be answered before its window goes on. */
bool zn_view_is_modal(struct zn_view *view);

/** Tells the app that others adjoin its window: no shadow, square corners. */
void zn_view_set_tiled(struct zn_view *view, bool tiled);

/** The app takes just one size for this window. */
bool zn_view_has_fixed_size(struct zn_view *view);

/** Asks the app whether it is still there. */
void zn_view_ping(struct zn_view *view);

/** ... and it hasn't answered yet. */
bool zn_view_is_pinged(struct zn_view *view);
