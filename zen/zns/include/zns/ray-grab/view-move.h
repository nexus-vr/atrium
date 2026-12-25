#pragma once

#include "zen/ray.h"
#include "zns/view.h"

/**
 * Moves a floating window with the ray, like carrying it: the point you
 * grabbed stays under the ray, the window keeps turning to face you, and
 * scrolling (thumbstick or mouse wheel) pushes it away or pulls it closer.
 *
 * Pushing the stick left or right picks a half of the wall instead, up or
 * down from there a quarter, pressing it all of it; an outline shows which,
 * and letting go of the window puts it there. A window that was on the wall
 * gets its old size back as it comes off.
 */
struct zns_view_move_ray_grab {
  struct zn_ray_grab base;

  struct zns_view *view;  // nonnull

  // the grabbed point: from the middle, as a share of the window's width, and
  // meters below its top edge (or its bottom edge, if that was nearer)
  float grab_share, grab_y;
  bool from_bottom;
  float distance;  // from the ray's origin to the grabbed point

  // in the tiling grid when the drag began: carried far enough, it leaves
  // the grid (the others close up); let go before that, it snaps back
  bool in_grid, pulled_out;
  bool on_wall;  // snapped still: it comes off when pulled a little
  vec3 start_center, start_tip;
  struct zns_view_lift start_lift;
  float start_pixel_per_meter;
  int64_t start_msec;

  struct {
    float pushed[2];  // lately, sideways and down
    bool done[2];     // that push has had its effect
    uint32_t last_msec;
  } stick;
  bool chosen;           // the outline shows what the stick picked...
  enum zns_snap refused;  // ... and not this part, though it is near

  struct wl_listener view_destroy_listener;
};

/**
 * @param view is nonnull
 */
void zns_view_move_ray_grab_start(struct zn_ray *ray, struct zns_view *view);
