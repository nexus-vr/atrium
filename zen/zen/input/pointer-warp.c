#include "zen/input/pointer-warp.h"

#include <cglm/cglm.h>
#include <pointer-warp-v1-protocol.h>
#include <wlr/types/wlr_seat.h>

#include "zen-common.h"
#include "zen/board.h"
#include "zen/cursor.h"
#include "zen/input/pointer.h"
#include "zen/ray.h"
#include "zen/scene.h"
#include "zen/server.h"
#include "zen/view.h"

/** Turns the ray to that place on the board, on the window as it hangs in the
 * room (the way back from zns_view_project). */
static void
zn_pointer_warp_turn_ray(
    struct zn_ray *ray, struct zn_view *view, double x, double y)
{
  struct wlr_fbox box;
  zn_view_get_surface_fbox(view, &box);
  float *size = view->geometry.size;
  float radius = zn_view_get_curve_radius(view);
  vec3 point = {(float)((x - box.x) / box.width) * size[0],
      (float)((box.y - y) / box.height) * size[1], 0};
  if (radius > 0) {
    float angle = (point[0] - size[0] / 2) / radius;
    point[0] = size[0] / 2 + radius * sinf(angle);
    point[2] = radius - radius * cosf(angle);
  }
  glm_mat4_mulv3(view->geometry.transform, point, 1, point);
  glm_vec3_sub(point, ray->origin, point);
  glm_vec3_normalize(point);
  ray->grab->impl->motion_relative(ray->grab, GLM_VEC3_ZERO,
      acosf(point[1]) - ray->angle.polar,
      atan2f(-point[2], point[0]) - ray->angle.azimuthal,
      (uint32_t)zn_server_now_msec());
}

static void
zn_pointer_warp_handle_warp(struct wl_client *client,
    struct wl_resource *resource, struct wl_resource *surface_resource,
    struct wl_resource *pointer, wl_fixed_t fixed_x, wl_fixed_t fixed_y,
    uint32_t serial)
{
  UNUSED(client);
  UNUSED(resource);
  struct zn_server *server = zn_server_get_singleton();
  struct wlr_seat_pointer_state *state =
      &server->input_manager->seat->wlr_seat->pointer_state;
  struct wlr_surface *surface = wlr_surface_from_resource(surface_resource);
  struct wlr_seat_client *seat_client =
      wlr_seat_client_from_pointer_resource(pointer);
  double x = wl_fixed_to_double(fixed_x), y = wl_fixed_to_double(fixed_y);
  if (seat_client == NULL || state->focused_surface != surface ||
      !zn_pointer_is_mouse() ||
      !wlr_seat_client_validate_event_serial(seat_client, serial) || x < 0 ||
      y < 0 || x > surface->current.width || y > surface->current.height)
    return;

  struct zn_cursor *cursor = server->scene->cursor;
  x += cursor->x - state->sx;
  y += cursor->y - state->sy;
  if (server->display_system == ZN_DISPLAY_SYSTEM_SCREEN) {
    cursor->grab->impl->motion_absolute(cursor->grab, cursor->board, x, y,
        (uint32_t)zn_server_now_msec());
  } else {
    struct zn_view *view = NULL;
    zn_board_get_surface_at(
        cursor->board, cursor->x, cursor->y, NULL, NULL, &view);
    if (view == NULL) view = server->scene->focused_view;  // dragged past it
    if (view == NULL) return;
    zn_pointer_warp_turn_ray(server->scene->ray, view, x, y);
    zn_pointer_note_mouse();
  }
  zn_pointer_frame();
}

static void
zn_pointer_warp_handle_destroy(
    struct wl_client *client, struct wl_resource *resource)
{
  UNUSED(client);
  wl_resource_destroy(resource);
}

static const struct wp_pointer_warp_v1_interface implementation = {
    .destroy = zn_pointer_warp_handle_destroy,
    .warp_pointer = zn_pointer_warp_handle_warp,
};

static void
zn_pointer_warp_bind(
    struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
  UNUSED(data);
  struct wl_resource *resource = wl_resource_create(
      client, &wp_pointer_warp_v1_interface, (int)version, id);
  if (resource == NULL) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(resource, &implementation, NULL, NULL);
}

void
zn_pointer_warp_create_global(struct wl_display *display)
{
  if (!wl_global_create(display, &wp_pointer_warp_v1_interface, 1, NULL,
          zn_pointer_warp_bind))
    zn_error("Failed to let apps move the pointer");
}
