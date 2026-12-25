#include <fractional-scale-v1-protocol.h>
#include <math.h>
#include <wlr/types/wlr_surface.h>
#include <zen-common.h>

#include "picture.h"

/** wp_fractional_scale_v1: how many pixels are worth drawing for a surface. */
struct zn_fractional_scale {
  struct wl_resource *resource;
  struct wlr_surface *surface;  // nullable: gone before this
  float scale;                  // as it was told last
  struct wl_list link;          // scale_list
  struct wl_listener surface_destroy_listener;
};

static struct wl_list scale_list;  // the newest first

static struct zn_fractional_scale *
zn_fractional_scale_find(struct wlr_surface *surface)
{
  struct zn_fractional_scale *self;
  wl_list_for_each (self, &scale_list, link) {
    if (self->surface == surface) return self;
  }
  return NULL;
}

void
zn_fractional_scale_send(struct wlr_surface *surface, float scale)
{
  struct zn_fractional_scale *self = zn_fractional_scale_find(surface);
  if (self == NULL || self->scale == scale) return;
  self->scale = scale;
  wp_fractional_scale_v1_send_preferred_scale(
      self->resource, lroundf(scale * 120));
}

static void
zn_fractional_scale_forget_surface(struct zn_fractional_scale *self)
{
  self->surface = NULL;
  wl_list_remove(&self->surface_destroy_listener.link);
  wl_list_init(&self->surface_destroy_listener.link);
}

static void
zn_fractional_scale_handle_surface_destroy(
    struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_fractional_scale *self =
      zn_container_of(listener, self, surface_destroy_listener);
  zn_fractional_scale_forget_surface(self);
}

static void
handle_resource_destroy(struct wl_resource *resource)
{
  struct zn_fractional_scale *self = wl_resource_get_user_data(resource);
  zn_fractional_scale_forget_surface(self);
  wl_list_remove(&self->link);
  free(self);
}

static const struct wp_fractional_scale_v1_interface scale_interface = {
    .destroy = zn_protocol_handle_destroy,
};

static void
handle_get_fractional_scale(struct wl_client *client,
    struct wl_resource *manager, uint32_t id, struct wl_resource *surface)
{
  struct wlr_surface *wlr_surface = wlr_surface_from_resource(surface);
  if (zn_fractional_scale_find(wlr_surface)) {
    wl_resource_post_error(manager,
        WP_FRACTIONAL_SCALE_MANAGER_V1_ERROR_FRACTIONAL_SCALE_EXISTS,
        "the surface has one already");
    return;
  }

  // An app's menus and dialogs are as near as its window. The right number
  // follows when Zen knows where the surface is (zen/view.c).
  float scale = 1;
  struct zn_fractional_scale *other;
  wl_list_for_each (other, &scale_list, link) {
    if (wl_resource_get_client(other->resource) != client) continue;
    scale = other->scale;
    break;
  }

  struct zn_fractional_scale *self = zalloc(sizeof *self);
  if (self == NULL) {
    wl_client_post_no_memory(client);
    return;
  }
  self->resource = zn_protocol_create_resource(client,
      &wp_fractional_scale_v1_interface, wl_resource_get_version(manager), id,
      &scale_interface, self, handle_resource_destroy);
  if (self->resource == NULL) {
    free(self);
    return;
  }
  self->surface = wlr_surface;
  wl_list_insert(&scale_list, &self->link);
  self->surface_destroy_listener.notify =
      zn_fractional_scale_handle_surface_destroy;
  wl_signal_add(&wlr_surface->events.destroy, &self->surface_destroy_listener);
  zn_fractional_scale_send(wlr_surface, scale);
}

static const struct wp_fractional_scale_manager_v1_interface interface = {
    .destroy = zn_protocol_handle_destroy,
    .get_fractional_scale = handle_get_fractional_scale,
};

void
zn_fractional_scale_init(struct wl_display *display)
{
  wl_list_init(&scale_list);
  zn_protocol_add_global(
      display, &wp_fractional_scale_manager_v1_interface, 1, &interface);
}
