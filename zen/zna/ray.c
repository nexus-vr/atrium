#include "ray.h"

#include <GLES3/gl32.h>
#include <time.h>
#include <zen-common.h>

#include "system.h"

#define RAY_INTERVAL_MSEC 11

static int64_t
zna_ray_now_msec(void)
{
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static void
zna_ray_send(struct zna_ray *self)
{
  self->pending = false;
  self->last_commit_msec = zna_ray_now_msec();
  if (self->virtual_object == NULL) return;
  struct zn_ray *ray = self->zn_ray;
  zna_ray_origin_unit_commit(self->origin_unit, ray);
  zna_ray_tip_unit_commit(self->tip_unit, ray);
  zna_ray_picture_unit_commit(self->sign_unit, ray, &ray->sign);
  zna_ray_picture_unit_commit(self->drag_unit, ray, &ray->drag);
  znr_virtual_object_commit(self->virtual_object);
}

static int
zna_ray_handle_commit_timer(void *data)
{
  struct zna_ray *self = data;
  if (self->pending) zna_ray_send(self);
  return 0;
}

void
zna_ray_commit(struct zna_ray *self)
{
  // The controller moves the ray up to 250 times a second; the headset draws
  // about 90 frames a second, so send at most one update per frame.
  int64_t since = zna_ray_now_msec() - self->last_commit_msec;
  if (since >= RAY_INTERVAL_MSEC || self->commit_timer == NULL) {
    zna_ray_send(self);
  } else {
    self->pending = true;
    wl_event_source_timer_update(
        self->commit_timer, (int)(RAY_INTERVAL_MSEC - since));
  }
}

/**
 * @param session must not be null
 */
static void
zna_ray_setup_renderer_objects(
    struct zna_ray *self, struct znr_session *session)
{
  UNUSED(session);
  struct znr_dispatcher *dispatcher = self->system->high_priority_dispatcher;
  self->virtual_object = znr_virtual_object_create(dispatcher);

  zna_ray_origin_unit_setup_renderer_objects(
      self->origin_unit, dispatcher, self->virtual_object);
  zna_ray_tip_unit_setup_renderer_objects(
      self->tip_unit, dispatcher, self->virtual_object);
  zna_ray_picture_unit_setup_renderer_objects(
      self->sign_unit, dispatcher, self->virtual_object);
  zna_ray_picture_unit_setup_renderer_objects(
      self->drag_unit, dispatcher, self->virtual_object);
  self->zn_ray->sign.changed = true;
  self->zn_ray->drag.changed = true;

  znr_virtual_object_commit(self->virtual_object);
}

static void
zna_ray_teardown_renderer_objects(struct zna_ray *self)
{
  zna_ray_origin_unit_teardown_renderer_objects(self->origin_unit);
  zna_ray_tip_unit_teardown_renderer_objects(self->tip_unit);
  zna_ray_picture_unit_teardown_renderer_objects(self->sign_unit);
  zna_ray_picture_unit_teardown_renderer_objects(self->drag_unit);

  if (self->virtual_object) {
    znr_virtual_object_destroy(self->virtual_object);
    self->virtual_object = NULL;
  }
}

static void
zna_ray_handle_session_created(struct wl_listener *listener, void *data)
{
  UNUSED(data);

  struct zna_ray *self =
      zn_container_of(listener, self, session_created_listener);
  struct znr_session *session = self->system->current_session;

  zna_ray_setup_renderer_objects(self, session);
}

static void
zna_ray_handle_session_destroyed(struct wl_listener *listener, void *data)
{
  UNUSED(data);

  struct zna_ray *self =
      zn_container_of(listener, self, session_destroyed_listener);

  zna_ray_teardown_renderer_objects(self);
}

struct zna_ray *
zna_ray_create(struct zn_ray *ray, struct zna_system *system)
{
  struct zna_ray *self;

  self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    goto err;
  }

  self->zn_ray = ray;
  self->system = system;
  self->virtual_object = NULL;

  self->origin_unit = zna_ray_origin_unit_create(system);
  if (self->origin_unit == NULL) {
    zn_error("Failed to create a zna_ray_origin_unit");
    goto err_free;
  }

  self->tip_unit = zna_ray_tip_unit_create(system);
  if (self->tip_unit == NULL) {
    zn_error("Failed to create a zna_ray_tip_unit");
    goto err_origin_unit;
  }

  self->sign_unit = zna_ray_picture_unit_create(system);
  self->drag_unit = zna_ray_picture_unit_create(system);
  if (self->sign_unit == NULL || self->drag_unit == NULL) {
    zn_error("Failed to create a zna_ray_picture_unit");
    goto err_tip_unit;
  }

  self->session_created_listener.notify = zna_ray_handle_session_created;
  wl_signal_add(
      &system->events.current_session_created, &self->session_created_listener);

  self->session_destroyed_listener.notify = zna_ray_handle_session_destroyed;
  wl_signal_add(&system->events.current_session_destroyed,
      &self->session_destroyed_listener);

  self->commit_timer = wl_event_loop_add_timer(
      wl_display_get_event_loop(system->display), zna_ray_handle_commit_timer,
      self);

  struct znr_session *session = self->system->current_session;
  if (session) {
    zna_ray_setup_renderer_objects(self, session);
  }

  return self;

err_tip_unit:
  zna_ray_tip_unit_destroy(self->tip_unit);

err_origin_unit:
  zna_ray_origin_unit_destroy(self->origin_unit);

err_free:
  free(self);

err:
  return NULL;
}

void
zna_ray_destroy(struct zna_ray *self)
{
  if (self->commit_timer) wl_event_source_remove(self->commit_timer);
  if (self->virtual_object) znr_virtual_object_destroy(self->virtual_object);
  zna_ray_picture_unit_destroy(self->drag_unit);
  zna_ray_picture_unit_destroy(self->sign_unit);
  zna_ray_tip_unit_destroy(self->tip_unit);
  zna_ray_origin_unit_destroy(self->origin_unit);
  wl_list_remove(&self->session_created_listener.link);
  wl_list_remove(&self->session_destroyed_listener.link);
  free(self);
}
