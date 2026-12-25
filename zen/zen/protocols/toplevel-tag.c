#include <wlr/types/wlr_xdg_shell.h>
#include <xdg-toplevel-tag-v1-protocol.h>
#include <zen-common.h>

#include "picture.h"

/** xdg_toplevel_tag_v1: an app's own name for a window ("main", "settings"),
 * the same each time it starts. */
struct zn_toplevel_tag {
  struct wlr_surface *surface;
  char *tag;
  struct wl_list link;  // tag_list
  struct wl_listener surface_destroy_listener;
};

static struct wl_list tag_list;

static struct zn_toplevel_tag *
zn_toplevel_tag_find(struct wlr_surface *surface)
{
  struct zn_toplevel_tag *self;
  wl_list_for_each (self, &tag_list, link) {
    if (self->surface == surface) return self;
  }
  return NULL;
}

const char *
zn_toplevel_tag_get(struct wlr_surface *surface)
{
  struct zn_toplevel_tag *self = zn_toplevel_tag_find(surface);
  return self ? self->tag : NULL;
}

static void
zn_toplevel_tag_handle_surface_destroy(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_toplevel_tag *self =
      zn_container_of(listener, self, surface_destroy_listener);
  wl_list_remove(&self->surface_destroy_listener.link);
  wl_list_remove(&self->link);
  free(self->tag);
  free(self);
}

static void
handle_set_toplevel_tag(struct wl_client *client, struct wl_resource *resource,
    struct wl_resource *toplevel, const char *tag)
{
  UNUSED(resource);
  struct wlr_xdg_surface *window =
      wlr_xdg_surface_from_toplevel_resource(toplevel);
  if (window == NULL) return;

  struct zn_toplevel_tag *self = zn_toplevel_tag_find(window->surface);
  if (self == NULL) {
    self = zalloc(sizeof *self);
    if (self == NULL) {
      wl_client_post_no_memory(client);
      return;
    }
    self->surface = window->surface;
    self->surface_destroy_listener.notify =
        zn_toplevel_tag_handle_surface_destroy;
    wl_signal_add(
        &self->surface->events.destroy, &self->surface_destroy_listener);
    wl_list_insert(&tag_list, &self->link);
  }
  free(self->tag);
  self->tag = strdup(tag);
}

static void
handle_set_toplevel_description(struct wl_client *client,
    struct wl_resource *resource, struct wl_resource *toplevel,
    const char *description)
{
  UNUSED(client);
  UNUSED(resource);
  UNUSED(toplevel);
  UNUSED(description);  // windows have their titles
}

static const struct xdg_toplevel_tag_manager_v1_interface interface = {
    .destroy = zn_protocol_handle_destroy,
    .set_toplevel_tag = handle_set_toplevel_tag,
    .set_toplevel_description = handle_set_toplevel_description,
};

void
zn_toplevel_tag_init(struct wl_display *display)
{
  wl_list_init(&tag_list);
  zn_protocol_add_global(
      display, &xdg_toplevel_tag_manager_v1_interface, 1, &interface);
}
