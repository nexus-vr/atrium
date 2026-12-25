#include <cglm/quat.h>
#include <math.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <xdg-toplevel-drag-v1-protocol.h>
#include <zen-common.h>

#include <types/wlr_data_device.h>  // of wlroots itself

#include "picture.h"
#include "zen/input/input-manager.h"
#include "zen/input/seat.h"
#include "zen/ray.h"
#include "zen/server.h"
#include "zen/toplevel-drag.h"
#include "zen/view.h"
#include "zen/xr-input.h"

#define CARRY_MSEC 11
// It hangs a little under the ray and in front of what is there, so the ray
// still reaches the windows it could go into. Meters
#define GAP 0.05f
#define NEARER 0.1f
#define MIN_DISTANCE 0.3f

// Let go, it stays there, though the browser asks to bring it forward
#define SETTLE_MSEC 500

/** xdg_toplevel_drag_v1: a tab pulled out of a browser is a window right away.
 * It goes along with the ray until it is let go or put into another window. */
struct zn_toplevel_drag {
  struct wlr_client_data_source *source;  // nullable: gone
  struct wlr_drag *drag;                  // nullable: not dragged now
  struct wlr_xdg_surface *window;         // nullable
  int x;           // where in the window the ray has it
  float reach;     // how far from the hand it was taken, meters
  float distance;  // and is now: nearer than what the ray meets
  bool carried;    // so this is its place:
  vec3 center;
  versor rotation;
  struct wl_event_source *timer;
  int64_t settled_msec;  // it was let go, and stays until then; 0: no more
  bool gone;             // the app doesn't need this any more

  struct wl_listener source_destroy_listener;
  struct wl_listener start_drag_listener;
  struct wl_listener drag_destroy_listener;
  struct wl_listener window_unmap_listener;
  struct wl_listener window_destroy_listener;
};

static void
forget(struct wl_listener *listener)
{
  wl_list_remove(&listener->link);
  wl_list_init(&listener->link);
}

static void
zn_toplevel_drag_destroy(struct zn_toplevel_drag *self)
{
  wl_event_source_remove(self->timer);
  wl_list_remove(&self->source_destroy_listener.link);
  wl_list_remove(&self->start_drag_listener.link);
  wl_list_remove(&self->drag_destroy_listener.link);
  wl_list_remove(&self->window_unmap_listener.link);
  wl_list_remove(&self->window_destroy_listener.link);
  free(self);
}

/** @return nullable: not in the room yet */
static struct zn_view *
zn_toplevel_drag_find_view(struct zn_toplevel_drag *self)
{
  struct zn_view *view;
  if (self->window == NULL) return NULL;
  wl_list_for_each (view, &zn_server_get_singleton()->scene->view_list, link) {
    if (view->surface == self->window->surface)
      return view->floating.placed ? view : NULL;
  }
  return NULL;
}

/** Where the window has to be to hang under the ray. */
static void
zn_toplevel_drag_aim(struct zn_toplevel_drag *self, struct zn_view *view)
{
  struct zn_server *server = zn_server_get_singleton();
  struct zn_ray *ray = server->scene->ray;

  // glides there: no jump at the edge of a window behind it
  float distance =
      fmaxf(fminf(self->reach, ray->length) - NEARER, MIN_DISTANCE);
  self->distance += (distance - self->distance) * 0.15f;

  vec3 tip, head;
  glm_vec3_scale(ray->direction, self->distance, tip);
  glm_vec3_add(ray->origin, tip, tip);
  // upright, faces the user as the windows behind it do
  if (!zn_xr_input_get_head_pose(server->xr_input, head, self->rotation))
    glm_vec3_copy(ray->origin, head);
  glm_quatv(self->rotation,
      atan2f(head[0] - view->floating.center[0],
          head[2] - view->floating.center[2]),
      (vec3){0, 1, 0});

  struct wlr_box content;
  view->impl->get_window_geom(view, &content);
  float meters = 1 / view->floating.pixel_per_meter;
  vec3 held = {
      (content.x + self->x - view->surface->current.width / 2.f) * meters,
      (view->surface->current.height / 2.f - content.y) * meters + GAP, 0};
  glm_quat_rotatev(self->rotation, held, held);
  glm_vec3_sub(tip, held, self->center);
  self->carried = true;
}

static int
zn_toplevel_drag_handle_timer(void *data)
{
  struct zn_toplevel_drag *self = data;
  struct wlr_seat *seat =
      zn_server_get_singleton()->input_manager->seat->wlr_seat;
  struct zn_view *view = zn_toplevel_drag_find_view(self);
  if (self->drag) {
    if (view) zn_toplevel_drag_aim(self, view);
  } else if (view == NULL || zn_server_now_msec() > self->settled_msec ||
             seat->pointer_state.button_count > 0) {
    self->settled_msec = 0;
    if (self->gone) zn_toplevel_drag_destroy(self);
    return 0;
  }

  if (view) {
    zn_toplevel_drag_hold(view);
    zn_view_set_floating_pose(view, self->center, self->rotation,
        view->floating.pixel_per_meter);
    zn_view_commit_appearance(view);
  }
  wl_event_source_timer_update(self->timer, CARRY_MSEC);
  return 0;
}

static void
zn_toplevel_drag_detach(struct zn_toplevel_drag *self)
{
  self->window = NULL;
  forget(&self->window_unmap_listener);
  forget(&self->window_destroy_listener);
}

static void
zn_toplevel_drag_handle_window_unmap(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_toplevel_drag *self =
      zn_container_of(listener, self, window_unmap_listener);
  zn_toplevel_drag_detach(self);
}

static void
zn_toplevel_drag_handle_window_destroy(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_toplevel_drag *self =
      zn_container_of(listener, self, window_destroy_listener);
  zn_toplevel_drag_detach(self);
}

static void
zn_toplevel_drag_handle_drag_destroy(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_toplevel_drag *self =
      zn_container_of(listener, self, drag_destroy_listener);
  self->drag = NULL;
  if (self->carried) self->settled_msec = zn_server_now_msec() + SETTLE_MSEC;
  forget(&self->drag_destroy_listener);
}

static void
zn_toplevel_drag_handle_start_drag(struct wl_listener *listener, void *data)
{
  struct zn_toplevel_drag *self =
      zn_container_of(listener, self, start_drag_listener);
  struct wlr_drag *drag = data;
  if (self->source == NULL || drag->source != &self->source->source) return;
  self->drag = drag;
  wl_signal_add(&drag->events.destroy, &self->drag_destroy_listener);
  self->reach = zn_server_get_singleton()->scene->ray->length;
  self->distance = fmaxf(self->reach - NEARER, MIN_DISTANCE);
  zn_toplevel_drag_handle_timer(self);
}

static void
zn_toplevel_drag_handle_source_destroy(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_toplevel_drag *self =
      zn_container_of(listener, self, source_destroy_listener);
  struct wlr_seat *seat =
      zn_server_get_singleton()->input_manager->seat->wlr_seat;
  // Let go where nothing takes it: wlroots calls that cancelled, and the app
  // would put the tab back. But that is how a window is left standing there.
  if (self->drag && self->window && seat->pointer_state.button_count == 0 &&
      wl_resource_get_version(self->source->resource) >=
          WL_DATA_SOURCE_DND_DROP_PERFORMED_SINCE_VERSION)
    wl_data_source_send_dnd_drop_performed(self->source->resource);
  self->source = NULL;
  forget(&self->source_destroy_listener);
}

static void
handle_drag_resource_destroy(struct wl_resource *resource)
{
  struct zn_toplevel_drag *self = wl_resource_get_user_data(resource);
  self->gone = true;
  if (self->settled_msec == 0) zn_toplevel_drag_destroy(self);
}

static void
handle_drag_destroy(struct wl_client *client, struct wl_resource *resource)
{
  UNUSED(client);
  struct zn_toplevel_drag *self = wl_resource_get_user_data(resource);
  if (self->drag) {
    wl_resource_post_error(resource, XDG_TOPLEVEL_DRAG_V1_ERROR_ONGOING_DRAG,
        "the drag has not ended");
    return;
  }
  wl_resource_destroy(resource);
}

static void
handle_attach(struct wl_client *client, struct wl_resource *resource,
    struct wl_resource *toplevel, int32_t x, int32_t y)
{
  UNUSED(client);
  UNUSED(y);  // it hangs under the ray
  struct zn_toplevel_drag *self = wl_resource_get_user_data(resource);
  if (self->window) {
    wl_resource_post_error(resource,
        XDG_TOPLEVEL_DRAG_V1_ERROR_TOPLEVEL_ATTACHED,
        "a window is attached already");
    return;
  }
  self->window = wlr_xdg_surface_from_toplevel_resource(toplevel);
  if (self->window == NULL) return;
  self->x = x;
  wl_signal_add(&self->window->events.unmap, &self->window_unmap_listener);
  wl_signal_add(&self->window->events.destroy, &self->window_destroy_listener);
  zn_toplevel_drag_handle_timer(self);
}

static const struct xdg_toplevel_drag_v1_interface drag_interface = {
    .destroy = handle_drag_destroy,
    .attach = handle_attach,
};

static void
handle_get_xdg_toplevel_drag(struct wl_client *client,
    struct wl_resource *manager, uint32_t id, struct wl_resource *data_source)
{
  struct wlr_client_data_source *source =
      client_data_source_from_resource(data_source);
  // it was used: the clipboard's has no actions
  if (source == NULL || source->finalized) {
    wl_resource_post_error(manager,
        XDG_TOPLEVEL_DRAG_MANAGER_V1_ERROR_INVALID_SOURCE,
        "the data source is in use");
    return;
  }

  struct zn_server *server = zn_server_get_singleton();
  struct zn_toplevel_drag *self = zalloc(sizeof *self);
  if (self == NULL) {
    wl_client_post_no_memory(client);
    return;
  }
  if (!zn_protocol_create_resource(client, &xdg_toplevel_drag_v1_interface,
          wl_resource_get_version(manager), id, &drag_interface, self,
          handle_drag_resource_destroy)) {
    free(self);
    return;
  }
  self->source = source;
  self->timer = wl_event_loop_add_timer(
      server->loop, zn_toplevel_drag_handle_timer, self);
  self->source_destroy_listener.notify = zn_toplevel_drag_handle_source_destroy;
  wl_signal_add(&source->source.events.destroy, &self->source_destroy_listener);
  self->start_drag_listener.notify = zn_toplevel_drag_handle_start_drag;
  wl_signal_add(&server->input_manager->seat->wlr_seat->events.start_drag,
      &self->start_drag_listener);
  self->drag_destroy_listener.notify = zn_toplevel_drag_handle_drag_destroy;
  wl_list_init(&self->drag_destroy_listener.link);
  self->window_unmap_listener.notify = zn_toplevel_drag_handle_window_unmap;
  wl_list_init(&self->window_unmap_listener.link);
  self->window_destroy_listener.notify = zn_toplevel_drag_handle_window_destroy;
  wl_list_init(&self->window_destroy_listener.link);
}

static const struct xdg_toplevel_drag_manager_v1_interface interface = {
    .destroy = zn_protocol_handle_destroy,
    .get_xdg_toplevel_drag = handle_get_xdg_toplevel_drag,
};

void
zn_toplevel_drag_init(struct wl_display *display)
{
  zn_protocol_add_global(
      display, &xdg_toplevel_drag_manager_v1_interface, 1, &interface);
}
