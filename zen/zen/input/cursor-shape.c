#include "zen/input/cursor-shape.h"

#include <cursor-shape-v1-protocol.h>
#include <wlr/types/wlr_seat.h>

#include "zen-common.h"
#include "zen/cursor.h"
#include "zen/server.h"

#define VERSION 2

// CSS's names, which the pointer themes use too, in the order of the protocol
static const char *const names[] = {
    NULL, "default", "context-menu", "help", "pointer", "progress", "wait",
    "cell", "crosshair", "text", "vertical-text", "alias", "copy", "move",
    "no-drop", "not-allowed", "grab", "grabbing", "e-resize", "n-resize",
    "ne-resize", "nw-resize", "s-resize", "se-resize", "sw-resize", "w-resize",
    "ew-resize", "ns-resize", "nesw-resize", "nwse-resize", "col-resize",
    "row-resize", "all-scroll", "zoom-in", "zoom-out",
    "dnd-ask", "all-resize",  // since version 2
};

static void
zn_cursor_shape_handle_destroy(
    struct wl_client *client, struct wl_resource *resource)
{
  UNUSED(client);
  wl_resource_destroy(resource);
}

static void
zn_cursor_shape_handle_set_shape(struct wl_client *client,
    struct wl_resource *resource, uint32_t serial, uint32_t shape)
{
  UNUSED(serial);
  struct zn_server *server = zn_server_get_singleton();
  uint32_t last = wl_resource_get_version(resource) >= 2
                      ? WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_ALL_RESIZE
                      : WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_ZOOM_OUT;
  if (shape == 0 || shape > last) {
    wl_resource_post_error(resource,
        WP_CURSOR_SHAPE_DEVICE_V1_ERROR_INVALID_SHAPE, "no shape %u", shape);
    return;
  }

  // only the app the pointer is on
  struct wlr_seat_client *focused =
      server->input_manager->seat->wlr_seat->pointer_state.focused_client;
  if (focused == NULL || focused->client != client) return;
  zn_cursor_set_xcursor(server->scene->cursor, names[shape]);
  zn_cursor_commit_appearance(server->scene->cursor);
}

static const struct wp_cursor_shape_device_v1_interface device_interface = {
    .destroy = zn_cursor_shape_handle_destroy,
    .set_shape = zn_cursor_shape_handle_set_shape,
};

/** For a pointer as for a drawing pen: both move the one pointer there is. */
static void
zn_cursor_shape_handle_get_device(struct wl_client *client,
    struct wl_resource *resource, uint32_t id, struct wl_resource *of)
{
  UNUSED(of);
  struct wl_resource *device =
      wl_resource_create(client, &wp_cursor_shape_device_v1_interface,
          wl_resource_get_version(resource), id);
  if (device == NULL) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(device, &device_interface, NULL, NULL);
}

static const struct wp_cursor_shape_manager_v1_interface manager_interface = {
    .destroy = zn_cursor_shape_handle_destroy,
    .get_pointer = zn_cursor_shape_handle_get_device,
    .get_tablet_tool_v2 = zn_cursor_shape_handle_get_device,
};

static void
zn_cursor_shape_bind(
    struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
  UNUSED(data);
  struct wl_resource *resource = wl_resource_create(
      client, &wp_cursor_shape_manager_v1_interface, (int)version, id);
  if (resource == NULL) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(resource, &manager_interface, NULL, NULL);
}

void
zn_cursor_shape_manager_create(struct wl_display *display)
{
  if (!wl_global_create(display, &wp_cursor_shape_manager_v1_interface, VERSION,
          NULL, zn_cursor_shape_bind))
    zn_error("Failed to offer pointer shapes");
}
