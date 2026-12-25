#pragma once

#include <cglm/types.h>

#include "desktop.h"

struct zna_frame;

/**
 * While a window is carried: the outline of the part of the wall
 * (zns/desktop.h) that it fills if it is let go now.
 */
struct zns_snap_ghost {
  enum zns_snap where;      // NONE: not shown
  struct zna_frame *frame;  // nullable
  vec3 center;
  vec2 size;  // meters
};

/** Shows it where this window would go; NONE takes it away. */
void zns_snap_ghost_show(
    struct zn_shell *shell, struct zns_view *view, enum zns_snap where);

/** The free part of the wall that this window is near, beside those that are
 * snapped there; NONE if there is none. */
enum zns_snap zns_snap_ghost_find_near(
    struct zn_shell *shell, struct zns_view *view);
