#pragma once

struct wl_display;

/**
 * Apps can put the pointer elsewhere on the window it is on, as 3D and drawing
 * programs do when a drag reaches the edge (wp_pointer_warp_v1). Only while the
 * mouse has the pointer: where a hand points is not the app's to say.
 */
void zn_pointer_warp_create_global(struct wl_display *display);
