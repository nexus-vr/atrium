#include <presentation-time-protocol.h>
#include <time.h>
#include <wlr/types/wlr_surface.h>
#include <zen-common.h>

#include "picture.h"
#include "zen/server.h"

#define HEADSET_REFRESH_NSEC (NSEC_PER_SEC / 60)

/** wp_presentation: tells a player when a picture was shown, or that it never
 * was. Not wlroots' own: that one mixes up pictures sent ahead
 * (commit-gate.c). */
struct zn_presentation_feedback {
  struct wl_resource *resource;
  struct wlr_surface *surface;
  uint32_t seq;         // of the commit it is about
  struct wl_list link;  // feedback_list
  struct wl_listener surface_commit_listener;
  struct wl_listener surface_destroy_listener;
};

static struct wl_list feedback_list;

/** @return < 0: its commit is still to come; > 0: a later one is there */
static int32_t
zn_presentation_feedback_get_age(struct zn_presentation_feedback *self)
{
  return (int32_t)(self->surface->current.seq - self->seq);
}

static void
zn_presentation_feedback_discard(struct zn_presentation_feedback *self)
{
  wp_presentation_feedback_send_discarded(self->resource);
  wl_resource_destroy(self->resource);
}

static void
zn_presentation_feedback_handle_surface_commit(
    struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_presentation_feedback *self =
      zn_container_of(listener, self, surface_commit_listener);
  if (zn_presentation_feedback_get_age(self) > 0)
    zn_presentation_feedback_discard(self);
}

static void
zn_presentation_feedback_handle_surface_destroy(
    struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_presentation_feedback *self =
      zn_container_of(listener, self, surface_destroy_listener);
  zn_presentation_feedback_discard(self);
}

void
zn_presentation_send_shown(struct wlr_surface *surface, struct timespec *when)
{
  struct zn_server *server = zn_server_get_singleton();
  bool headset = server->display_system == ZN_DISPLAY_SYSTEM_IMMERSIVE;
  struct zn_presentation_feedback *self, *tmp;
  wl_list_for_each_safe (self, tmp, &feedback_list, link) {
    if (self->surface != surface || zn_presentation_feedback_get_age(self) < 0)
      continue;
    wp_presentation_feedback_send_presented(self->resource,
        (uint64_t)when->tv_sec >> 32, when->tv_sec & 0xffffffff, when->tv_nsec,
        headset ? HEADSET_REFRESH_NSEC : 0, 0, 0, 0);
    wl_resource_destroy(self->resource);
  }
}

static void
handle_feedback_resource_destroy(struct wl_resource *resource)
{
  struct zn_presentation_feedback *self = wl_resource_get_user_data(resource);
  wl_list_remove(&self->surface_commit_listener.link);
  wl_list_remove(&self->surface_destroy_listener.link);
  wl_list_remove(&self->link);
  free(self);
}

static void
handle_feedback(struct wl_client *client, struct wl_resource *presentation,
    struct wl_resource *surface, uint32_t id)
{
  struct zn_presentation_feedback *self = zalloc(sizeof *self);
  if (self == NULL) {
    wl_client_post_no_memory(client);
    return;
  }
  self->resource = zn_protocol_create_resource(client,
      &wp_presentation_feedback_interface,
      wl_resource_get_version(presentation), id, NULL, self,
      handle_feedback_resource_destroy);
  if (self->resource == NULL) {
    free(self);
    return;
  }
  self->surface = wlr_surface_from_resource(surface);
  self->seq = self->surface->pending.seq;
  self->surface_commit_listener.notify =
      zn_presentation_feedback_handle_surface_commit;
  wl_signal_add(
      &self->surface->events.commit, &self->surface_commit_listener);
  self->surface_destroy_listener.notify =
      zn_presentation_feedback_handle_surface_destroy;
  wl_signal_add(
      &self->surface->events.destroy, &self->surface_destroy_listener);
  wl_list_insert(&feedback_list, &self->link);
}

static const struct wp_presentation_interface interface = {
    .destroy = zn_protocol_handle_destroy,
    .feedback = handle_feedback,
};

static void
bind(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
  UNUSED(data);
  struct wl_resource *resource = zn_protocol_create_resource(
      client, &wp_presentation_interface, version, id, &interface, NULL, NULL);
  if (resource) wp_presentation_send_clock_id(resource, CLOCK_MONOTONIC);
}

void
zn_presentation_init(struct wl_display *display)
{
  wl_list_init(&feedback_list);
  wl_global_create(display, &wp_presentation_interface, 1, NULL, bind);
}
