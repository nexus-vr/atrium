#include "zen/input/pointer.h"

#include <cglm/vec3.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_relative_pointer_v1.h>
#include <wlr/types/wlr_surface.h>

#include "zen-common.h"
#include "zen/cursor.h"
#include "zen/input/click-assist.h"
#include "zen/ray.h"
#include "zen/server.h"

void
zn_pointer_move(double x, double y, uint32_t time_msec)
{
  struct zn_server *server = zn_server_get_singleton();
  if (server->display_system == ZN_DISPLAY_SYSTEM_SCREEN) {
    struct zn_cursor *cursor = server->scene->cursor;
    cursor->grab->impl->motion_relative(cursor->grab, x, y, time_msec);
  } else {
    struct zn_ray *ray = server->scene->ray;
    ray->grab->impl->motion_relative(
        ray->grab, GLM_VEC3_ZERO, y * 0.001, -x * 0.001, time_msec);
    zn_pointer_note_mouse();
  }
}

static vec2 mouse_angle;  // of the ray

void
zn_pointer_note_mouse(void)
{
  struct zn_ray *ray = zn_server_get_singleton()->scene->ray;
  mouse_angle[0] = ray->angle.polar;
  mouse_angle[1] = ray->angle.azimuthal;
}

bool
zn_pointer_is_mouse(void)
{
  struct zn_server *server = zn_server_get_singleton();
  struct zn_ray *ray = server->scene->ray;
  return server->display_system == ZN_DISPLAY_SYSTEM_SCREEN ||
         (mouse_angle[0] == ray->angle.polar &&
             mouse_angle[1] == ray->angle.azimuthal);
}

void
zn_pointer_button(
    uint32_t button, enum wlr_button_state state, uint32_t time_msec)
{
  struct zn_server *server = zn_server_get_singleton();
  if (state == WLR_BUTTON_PRESSED) {
    server->input_manager->seat->pressing_button_count++;
  } else {
    server->input_manager->seat->pressing_button_count--;
  }

  if (server->display_system == ZN_DISPLAY_SYSTEM_SCREEN) {
    struct zn_cursor *cursor = server->scene->cursor;
    cursor->grab->impl->button(cursor->grab, time_msec, button, state);
  } else {
    struct zn_ray *ray = server->scene->ray;
    ray->grab->impl->button(ray->grab, time_msec, button, state);
  }
}

void
zn_pointer_frame(void)
{
  struct zn_server *server = zn_server_get_singleton();

  if (server->display_system == ZN_DISPLAY_SYSTEM_SCREEN) {
    struct zn_cursor *cursor = server->scene->cursor;
    cursor->grab->impl->frame(cursor->grab);
  } else {
    struct zn_ray *ray = server->scene->ray;
    ray->grab->impl->frame(ray->grab);
  }
}

static void
zn_pointer_send_click(uint32_t button, bool pressed)
{
  zn_pointer_button(button, pressed ? WLR_BUTTON_PRESSED : WLR_BUTTON_RELEASED,
      (uint32_t)zn_server_now_msec());
  zn_pointer_frame();
}

static void
zn_pointer_handle_motion(struct wl_listener *listener, void *data)
{
  UNUSED(listener);
  struct zn_server *server = zn_server_get_singleton();
  struct wlr_event_pointer_motion *event = data;
  zn_server_note_activity();

  // raw movement for games and 3D apps (to the app under the pointer)
  if (server->relative_pointer_manager) {
    wlr_relative_pointer_manager_v1_send_relative_motion(
        server->relative_pointer_manager,
        server->input_manager->seat->wlr_seat,
        (uint64_t)event->time_msec * 1000, event->delta_x, event->delta_y,
        event->unaccel_dx, event->unaccel_dy);
  }
  // locked by the app (mouse look): the pointer stays where it is
  zn_server_update_pointer_constraint();
  if (zn_server_pointer_locked()) {
    struct wlr_seat *seat = server->input_manager->seat->wlr_seat;
    wlr_seat_pointer_notify_frame(seat);
    return;
  }

  static vec3 moved = {0, 0, 0};
  moved[0] += event->delta_x * 0.001;
  moved[1] += event->delta_y * 0.001;
  if (zn_click_assist_note_motion(moved, zn_pointer_send_click)) return;
  zn_pointer_move(event->delta_x, event->delta_y, event->time_msec);
}

static void
zn_pointer_handle_button(struct wl_listener *listener, void *data)
{
  UNUSED(listener);
  struct wlr_event_pointer_button *event = data;
  zn_server_note_activity();
  if (zn_click_assist_note_button(event->button,
          event->state == WLR_BUTTON_PRESSED, true, zn_pointer_send_click))
    return;
  zn_pointer_button(event->button, event->state, event->time_msec);
}

static void
zn_pointer_handle_axis(struct wl_listener *listener, void *data)
{
  UNUSED(listener);
  struct zn_server *server = zn_server_get_singleton();
  struct wlr_event_pointer_axis *event = data;

  if (server->display_system == ZN_DISPLAY_SYSTEM_SCREEN) {
    struct zn_cursor *cursor = server->scene->cursor;
    cursor->grab->impl->axis(cursor->grab, event->time_msec, event->source,
        event->orientation, event->delta, event->delta_discrete);
  } else {
    struct zn_ray *ray = server->scene->ray;
    ray->grab->impl->axis(ray->grab, event->time_msec, event->source,
        event->orientation, event->delta, event->delta_discrete);
  }
}

static void
zn_pointer_handle_frame(struct wl_listener *listener, void *data)
{
  UNUSED(listener);
  UNUSED(data);
  zn_pointer_frame();
}

struct zn_pointer *
zn_pointer_create(struct wlr_input_device *wlr_input_device)
{
  struct zn_pointer *self;

  if (!zn_assert(wlr_input_device->type == WLR_INPUT_DEVICE_POINTER,
          "Wrong type - expect: %d, actual: %d", WLR_INPUT_DEVICE_POINTER,
          wlr_input_device->type)) {
    goto err;
  }

  self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    goto err;
  }

  self->motion_listener.notify = zn_pointer_handle_motion;
  wl_signal_add(
      &wlr_input_device->pointer->events.motion, &self->motion_listener);

  self->button_listener.notify = zn_pointer_handle_button;
  wl_signal_add(
      &wlr_input_device->pointer->events.button, &self->button_listener);

  self->axis_listener.notify = zn_pointer_handle_axis;
  wl_signal_add(&wlr_input_device->pointer->events.axis, &self->axis_listener);

  self->frame_listener.notify = zn_pointer_handle_frame;
  wl_signal_add(
      &wlr_input_device->pointer->events.frame, &self->frame_listener);

  zn_gestures_init(&self->gestures, wlr_input_device->pointer);

  return self;

err:
  return NULL;
}

void
zn_pointer_destroy(struct zn_pointer *self)
{
  zn_gestures_fini(&self->gestures);
  wl_list_remove(&self->motion_listener.link);
  wl_list_remove(&self->button_listener.link);
  wl_list_remove(&self->axis_listener.link);
  wl_list_remove(&self->frame_listener.link);
  free(self);
}
