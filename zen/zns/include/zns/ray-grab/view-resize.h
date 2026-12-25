#pragma once

#include <cglm/types.h>

#include "zen/ray.h"
#include "zns/resize.h"

/** Resizes a window by one or two of its edges: they follow the ray. */
struct zns_view_resize_ray_grab {
  struct zn_ray_grab base;

  struct zns_resize resize;

  // where the drag began, meters from the window's top-left corner, on the
  // plane the window had then
  mat4 start_transform;
  vec2 start_point;
  struct wl_listener view_destroy_listener;
};

/**
 * @param view is nonnull
 * @param edges enum wlr_edges
 */
void zns_view_resize_ray_grab_start(
    struct zn_ray *ray, struct zns_view *view, uint32_t edges);
