#pragma once

#include <cglm/types.h>
#include <wlr/types/wlr_surface.h>

struct zn_view_child;

struct zn_view_child_interface {
  void (*get_toplevel_coords)(struct zn_view_child *child, double child_sx,
      double child_sy, double *toplevel_sx, double *toplevel_sy);
};

/** Normally destroyed before its zn_view. A popup can outlive its window (or
 * map before it): `view` is then NULL and the popup is simply not shown. */
struct zn_view_child {
  void *user_data;
  struct wlr_surface *surface;  // nonnull
  struct zn_picture *picture;   // nonnull: all that the app shows in it

  const struct zn_view_child_interface *impl;

  struct zn_view *view;  // nullable: see above

  struct {
    vec2 size;
    mat4 transform;  // translation and rotation only
    // x of the parent window's bend axis in this surface's local space, and
    // the bend radius (0: flat); see ZN_VIEW_CURVE_RADIUS
    float curve_center;
    float curve_radius;
  } geometry;

  struct wl_listener commit_listener;
  struct wl_listener view_destroy_listener;

  struct zna_view_child *_appearance;  // be private
  uint32_t appearance_damage;
};

struct zn_view_child *zn_view_child_create(struct wlr_surface *surface,
    struct zn_view *view, const struct zn_view_child_interface *impl,
    void *user_data);

void zn_view_child_destroy(struct zn_view_child *self);
