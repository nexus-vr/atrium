#include <wayland-server-protocol.h>
#include <zen-common.h>

#include "picture.h"

struct zn_protocol_global {
  const struct wl_interface *interface;
  const void *implementation;
};

struct wl_resource *
zn_protocol_create_resource(struct wl_client *client,
    const struct wl_interface *interface, int version, uint32_t id,
    const void *implementation, void *data, wl_resource_destroy_func_t destroy)
{
  struct wl_resource *resource =
      wl_resource_create(client, interface, version, id);
  if (resource) {
    wl_resource_set_implementation(resource, implementation, data, destroy);
  } else {
    wl_client_post_no_memory(client);
  }
  return resource;
}

static void
zn_protocol_handle_bind(
    struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
  struct zn_protocol_global *self = data;
  zn_protocol_create_resource(
      client, self->interface, version, id, self->implementation, NULL, NULL);
}

void
zn_protocol_add_global(struct wl_display *display,
    const struct wl_interface *interface, int version,
    const void *implementation)
{
  struct zn_protocol_global *self = zalloc(sizeof *self);  // for good
  if (self == NULL) return;
  self->interface = interface;
  self->implementation = implementation;
  wl_global_create(display, interface, version, self, zn_protocol_handle_bind);
}

void
zn_protocol_handle_destroy(
    struct wl_client *client, struct wl_resource *resource)
{
  UNUSED(client);
  wl_resource_destroy(resource);
}

/* --- wl_fixes: what the core protocol forgot ------------------------------- */

static void
handle_destroy_registry(struct wl_client *client, struct wl_resource *resource,
    struct wl_resource *registry)
{
  UNUSED(client);
  UNUSED(resource);
  wl_resource_destroy(registry);
}

static const struct wl_fixes_interface fixes_interface = {
    .destroy = zn_protocol_handle_destroy,
    .destroy_registry = handle_destroy_registry,
};

void
zn_fixes_init(struct wl_display *display)
{
  zn_protocol_add_global(display, &wl_fixes_interface, 1, &fixes_interface);
}
