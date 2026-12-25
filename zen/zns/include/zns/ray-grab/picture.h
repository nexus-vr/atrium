#pragma once

#include "zen/ray.h"
#include "zns/view.h"

/**
 * A press on a window's picture in the overview: let go, it is picked;
 * carried off, its window goes to the workspace it is dropped on, or the
 * picture back to its place.
 */
struct zns_picture_ray_grab {
  struct zn_ray_grab base;

  struct zns_view *view;
  float distance;       // of the ray's tip
  vec3 start_tip;
  int64_t carried_msec;  // since when; 0: not yet

  // it goes from here to hang below the tip, smaller: nothing it could be
  // dropped on is hidden
  vec3 start_offset;  // from the tip
  float start_pixel_per_meter;

  struct wl_listener view_destroy_listener;
};

void zns_picture_ray_grab_start(struct zn_ray *ray, struct zns_view *view);
