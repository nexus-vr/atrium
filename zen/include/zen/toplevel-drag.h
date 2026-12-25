#pragma once

struct zn_view;

/**
 * A window goes along with a drag (zen/protocols/toplevel-drag.c): the shell
 * lets go of it. No glide, tile or edge moves it meanwhile.
 */
void zn_toplevel_drag_hold(struct zn_view *view);
