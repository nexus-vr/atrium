#include "zns/ray-grab/view-resize.h"

#include <cglm/affine.h>
#include <cglm/mat4.h>
#include <cglm/vec2.h>
#include <cglm/vec3.h>
#include <math.h>
#include <wlr/util/edges.h>
#include <zen-common.h>

#include "zen/appearance/ray.h"
#include "zen/input/input-manager.h"
#include "zen/input/seat.h"
#include "zen/server.h"
#include "zns/shell.h"
#include "zns/view.h"

static void zns_view_resize_ray_grab_destroy(
    struct zns_view_resize_ray_grab *self);

/**
 * Where the ray meets the window's plane, in meters from the window's
 * top-left corner, x right and y down. False when the ray runs parallel or
 * points away.
 */
static bool
zns_view_resize_project_on(mat4 transform, vec3 origin, vec3 direction,
    vec2 point, float *distance)
{
  mat4 inverse;
  glm_mat4_inv(transform, inverse);

  vec3 local_origin, local_direction;
  glm_mat4_mulv3(inverse, origin, 1, local_origin);
  glm_mat4_mulv3(inverse, direction, 0, local_direction);

  // the window lies on z = 0 of its own space
  if (fabsf(local_direction[2]) < 1e-6f) return false;
  float t = -local_origin[2] / local_direction[2];
  if (t <= 0) return false;

  point[0] = local_origin[0] + local_direction[0] * t;
  point[1] = -(local_origin[1] + local_direction[1] * t);
  if (distance) *distance = t;
  return true;
}

static void
zns_view_resize_ray_grab_apply(struct zns_view_resize_ray_grab *self, bool last)
{
  struct zn_ray *ray = self->base.ray;
  vec2 point, moved;
  float distance;

  if (!zns_view_resize_project_on(self->start_transform, ray->origin,
          ray->direction, point, &distance)) {
    return;
  }
  zn_ray_set_length(ray, distance);
  zna_ray_commit(ray->appearance);
  glm_vec2_sub(point, self->start_point, moved);

  zns_resize_to(&self->resize, moved, last);
}

static void
zns_view_resize_ray_grab_motion_relative(struct zn_ray_grab *grab_base,
    vec3 origin, float polar, float azimuthal, uint32_t time_msec)
{
  UNUSED(time_msec);
  struct zns_view_resize_ray_grab *self =
      zn_container_of(grab_base, self, base);
  struct zn_ray *ray = self->base.ray;

  zns_ray_grab_move(ray, origin, polar, azimuthal);

  zns_view_resize_ray_grab_apply(self, false);
}

static void
zns_view_resize_ray_grab_button(struct zn_ray_grab *grab_base,
    uint32_t time_msec, uint32_t button, enum wlr_button_state state)
{
  UNUSED(time_msec);
  UNUSED(button);
  struct zns_view_resize_ray_grab *self =
      zn_container_of(grab_base, self, base);
  struct zn_server *server = zn_server_get_singleton();

  if (state == WLR_BUTTON_RELEASED &&
      server->input_manager->seat->pressing_button_count == 0) {
    zns_view_resize_ray_grab_apply(self, true);
    zn_ray_end_grab(self->base.ray);
  }
}

static void
zns_view_resize_ray_grab_axis(struct zn_ray_grab *grab_base,
    uint32_t time_msec, enum wlr_axis_source source,
    enum wlr_axis_orientation orientation, double delta,
    int32_t delta_discrete)
{
  UNUSED(grab_base);
  UNUSED(time_msec);
  UNUSED(source);
  UNUSED(orientation);
  UNUSED(delta);
  UNUSED(delta_discrete);
}

static void
zns_view_resize_ray_grab_frame(struct zn_ray_grab *grab_base)
{
  UNUSED(grab_base);
}

static void
zns_view_resize_ray_grab_rebase(struct zn_ray_grab *grab_base)
{
  UNUSED(grab_base);
}

static void
zns_view_resize_ray_grab_cancel(struct zn_ray_grab *grab_base)
{
  struct zns_view_resize_ray_grab *self =
      zn_container_of(grab_base, self, base);
  zns_view_resize_ray_grab_destroy(self);
}

static const struct zn_ray_grab_interface implementation = {
    .motion_relative = zns_view_resize_ray_grab_motion_relative,
    .button = zns_view_resize_ray_grab_button,
    .axis = zns_view_resize_ray_grab_axis,
    .frame = zns_view_resize_ray_grab_frame,
    .rebase = zns_view_resize_ray_grab_rebase,
    .cancel = zns_view_resize_ray_grab_cancel,
};

static void
zns_view_resize_ray_grab_handle_view_destroy(
    struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zns_view_resize_ray_grab *self =
      zn_container_of(listener, self, view_destroy_listener);

  if (self->base.ray->grab == &self->base) {
    zn_ray_end_grab(self->base.ray);
  }
}

static void
zns_view_resize_ray_grab_destroy(struct zns_view_resize_ray_grab *self)
{
  zns_resize_end(&self->resize);
  wl_list_remove(&self->view_destroy_listener.link);
  free(self);
}

void
zns_view_resize_ray_grab_start(
    struct zn_ray *ray, struct zns_view *view, uint32_t edges)
{
  struct zn_server *server = zn_server_get_singleton();
  struct zn_view *zn_view = view->zn_view;

  if (!zn_view->floating.placed) return;
  if (server->input_manager->seat->pressing_button_count == 0) return;

  vec2 point;
  if (!zns_view_resize_project_on(zn_view->geometry.transform, ray->origin,
          ray->direction, point, NULL)) {
    return;
  }

  struct zns_view_resize_ray_grab *self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    return;
  }

  self->base.impl = &implementation;
  glm_vec2_copy(point, self->start_point);
  glm_mat4_copy(zn_view->geometry.transform, self->start_transform);

  self->view_destroy_listener.notify =
      zns_view_resize_ray_grab_handle_view_destroy;
  wl_signal_add(&view->events.destroy, &self->view_destroy_listener);

  if (edges != view->hover_edges) {  // the app asked
    float middle = edges & (WLR_EDGE_LEFT | WLR_EDGE_RIGHT) ? point[1] : point[0];
    view->hover_at = middle;
  }
  zn_shell_ray_clear_focus(server->shell);
  zns_resize_begin(&self->resize, view, edges);
  zn_ray_start_grab(ray, &self->base);
}
