#include <drm_fourcc.h>
#include <single-pixel-buffer-v1-protocol.h>
#include <wlr/types/wlr_buffer.h>
#include <zen-common.h>

#include "picture.h"

/** wp_single_pixel_buffer_v1: one colour, that a viewport stretches. */
struct zn_single_pixel_buffer {
  struct wlr_buffer base;
  struct wl_resource *resource;  // nullable: the app has destroyed it
  struct wl_listener release_listener;
  uint32_t argb;
};

static bool
zn_single_pixel_buffer_begin_data_ptr_access(struct wlr_buffer *base,
    uint32_t flags, void **data, uint32_t *format, size_t *stride)
{
  struct zn_single_pixel_buffer *self = zn_container_of(base, self, base);
  if (flags & ~WLR_BUFFER_DATA_PTR_ACCESS_READ) return false;
  *data = &self->argb;
  *format = DRM_FORMAT_ARGB8888;
  *stride = sizeof self->argb;
  return true;
}

static void
zn_single_pixel_buffer_end_data_ptr_access(struct wlr_buffer *base)
{
  UNUSED(base);
}

static void
zn_single_pixel_buffer_destroy(struct wlr_buffer *base)
{
  struct zn_single_pixel_buffer *self = zn_container_of(base, self, base);
  wl_list_remove(&self->release_listener.link);
  if (self->resource) wl_resource_set_user_data(self->resource, NULL);
  free(self);
}

static const struct wlr_buffer_impl buffer_impl = {
    .destroy = zn_single_pixel_buffer_destroy,
    .begin_data_ptr_access = zn_single_pixel_buffer_begin_data_ptr_access,
    .end_data_ptr_access = zn_single_pixel_buffer_end_data_ptr_access,
};

static void
zn_single_pixel_buffer_handle_release(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_single_pixel_buffer *self =
      zn_container_of(listener, self, release_listener);
  if (self->resource) wl_buffer_send_release(self->resource);
}

static const struct wl_buffer_interface buffer_interface = {
    .destroy = zn_protocol_handle_destroy,
};

static void
handle_buffer_resource_destroy(struct wl_resource *resource)
{
  struct zn_single_pixel_buffer *self = wl_resource_get_user_data(resource);
  if (self == NULL) return;
  self->resource = NULL;
  wlr_buffer_drop(&self->base);
}

static bool
is_single_pixel_buffer(struct wl_resource *resource)
{
  return wl_resource_instance_of(
      resource, &wl_buffer_interface, &buffer_interface);
}

static struct wlr_buffer *
get_single_pixel_buffer(struct wl_resource *resource)
{
  struct zn_single_pixel_buffer *self = wl_resource_get_user_data(resource);
  return &self->base;
}

static const struct wlr_buffer_resource_interface resource_interface = {
    .name = "single pixel",
    .is_instance = is_single_pixel_buffer,
    .from_resource = get_single_pixel_buffer,
};

static void
handle_create_buffer(struct wl_client *client, struct wl_resource *manager,
    uint32_t id, uint32_t r, uint32_t g, uint32_t b, uint32_t a)
{
  UNUSED(manager);
  struct zn_single_pixel_buffer *self = zalloc(sizeof *self);
  if (self == NULL) {
    wl_client_post_no_memory(client);
    return;
  }
  wlr_buffer_init(&self->base, &buffer_impl, 1, 1);
  self->release_listener.notify = zn_single_pixel_buffer_handle_release;
  wl_signal_add(&self->base.events.release, &self->release_listener);
  self->argb = (a >> 24) << 24 | (r >> 24) << 16 | (g >> 24) << 8 | b >> 24;

  self->resource = zn_protocol_create_resource(client, &wl_buffer_interface, 1,
      id, &buffer_interface, self, handle_buffer_resource_destroy);
  if (self->resource == NULL) wlr_buffer_drop(&self->base);
}

static const struct wp_single_pixel_buffer_manager_v1_interface interface = {
    .destroy = zn_protocol_handle_destroy,
    .create_u32_rgba_buffer = handle_create_buffer,
};

void
zn_single_pixel_init(struct wl_display *display)
{
  wlr_buffer_register_resource_interface(&resource_interface);
  zn_protocol_add_global(display, &wp_single_pixel_buffer_manager_v1_interface,
      1, &interface);
}
