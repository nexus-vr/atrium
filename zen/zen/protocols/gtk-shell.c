#include <gtk-shell-protocol.h>
#include <linux/input-event-codes.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/types/wlr_surface.h>
#include <zen-common.h>

#include "picture.h"
#include "zen/bell.h"
#include "zen/scene.h"
#include "zen/server.h"
#include "zen/shell/shell.h"
#include "zen/view.h"

/** gtk_shell1: what GTK apps tell a desktop beyond the common protocols. GTK 3
 * knows no other way to say that a dialog is modal, or to ring the bell.
 * Bringing a window forward goes by xdg_activation. */

// 6 is about wl_surface.offset, which GTK uses only from wl_surface 5 on: wlroots
// 0.15 has 4
#define VERSION 7

struct zn_gtk_surface {
  struct wlr_surface *surface;  // nullable: gone before this
  bool modal;
  char *a11y_name, *a11y_path;  // nullable: where a screen reader finds it
  struct wl_list link;  // gtk_surface_list
  struct wl_listener surface_destroy_listener;
};

static struct wl_list gtk_surface_list;

bool
zn_gtk_surface_is_modal(struct wlr_surface *surface)
{
  struct zn_gtk_surface *self;
  wl_list_for_each (self, &gtk_surface_list, link) {
    if (self->surface == surface) return self->modal;
  }
  return false;
}

bool
zn_gtk_surface_get_a11y(
    struct wlr_surface *surface, const char **name, const char **path)
{
  struct zn_gtk_surface *self;
  wl_list_for_each (self, &gtk_surface_list, link) {
    if (self->surface != surface || self->a11y_name == NULL) continue;
    *name = self->a11y_name;
    *path = self->a11y_path;
    return true;
  }
  return false;
}

static void
zn_gtk_surface_handle_surface_destroy(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_gtk_surface *self =
      zn_container_of(listener, self, surface_destroy_listener);
  self->surface = NULL;
  wl_list_remove(&self->surface_destroy_listener.link);
  wl_list_init(&self->surface_destroy_listener.link);
}

static void
handle_gtk_surface_resource_destroy(struct wl_resource *resource)
{
  struct zn_gtk_surface *self = wl_resource_get_user_data(resource);
  wl_list_remove(&self->surface_destroy_listener.link);
  wl_list_remove(&self->link);
  free(self->a11y_name);
  free(self->a11y_path);
  free(self);
}

static void
handle_set_dbus_properties(struct wl_client *client,
    struct wl_resource *resource, const char *application_id,
    const char *app_menu_path, const char *menubar_path,
    const char *window_object_path, const char *application_object_path,
    const char *unique_bus_name)
{
  UNUSED(client);
  UNUSED(resource);
  UNUSED(application_id);
  UNUSED(app_menu_path);
  UNUSED(menubar_path);
  UNUSED(window_object_path);
  UNUSED(application_object_path);
  UNUSED(unique_bus_name);
}

static void
handle_set_modal(struct wl_client *client, struct wl_resource *resource)
{
  UNUSED(client);
  struct zn_gtk_surface *self = wl_resource_get_user_data(resource);
  self->modal = true;
}

static void
handle_unset_modal(struct wl_client *client, struct wl_resource *resource)
{
  UNUSED(client);
  struct zn_gtk_surface *self = wl_resource_get_user_data(resource);
  self->modal = false;
}

static void
handle_present(
    struct wl_client *client, struct wl_resource *resource, uint32_t time)
{
  UNUSED(client);
  UNUSED(resource);
  UNUSED(time);
}

/** Also of gtk_shell1, for its startup IDs. */
static void
handle_startup_id(struct wl_client *client, struct wl_resource *resource,
    const char *startup_id)
{
  UNUSED(client);
  UNUSED(resource);
  UNUSED(startup_id);
}

/** A click on the title bar that the app draws itself: as on the window's bar. */
static void
handle_titlebar_gesture(struct wl_client *client, struct wl_resource *resource,
    uint32_t serial, struct wl_resource *seat, uint32_t gesture)
{
  UNUSED(client);
  UNUSED(serial);
  UNUSED(seat);
  struct zn_gtk_surface *self = wl_resource_get_user_data(resource);
  struct zn_server *server = zn_server_get_singleton();
  static const uint32_t buttons[] = {
      [GTK_SURFACE1_GESTURE_DOUBLE_CLICK] = BTN_LEFT,
      [GTK_SURFACE1_GESTURE_RIGHT_CLICK] = BTN_RIGHT,
      [GTK_SURFACE1_GESTURE_MIDDLE_CLICK] = BTN_MIDDLE,
  };
  if (gesture < GTK_SURFACE1_GESTURE_DOUBLE_CLICK ||
      gesture > GTK_SURFACE1_GESTURE_MIDDLE_CLICK) {
    wl_resource_post_error(resource, GTK_SURFACE1_ERROR_INVALID_GESTURE,
        "there is no gesture %u", gesture);
    return;
  }
  if (self->surface == NULL || server->screen_locked) return;
  struct zn_view *view;
  wl_list_for_each (view, &server->scene->view_list, link) {
    if (view->surface != self->surface) continue;
    zn_shell_click_title(server->shell, view, buttons[gesture]);
    return;
  }
}

static void
handle_set_a11y_properties(struct wl_client *client,
    struct wl_resource *resource, const char *name, const char *path)
{
  UNUSED(client);
  struct zn_gtk_surface *self = wl_resource_get_user_data(resource);
  free(self->a11y_name);
  free(self->a11y_path);
  self->a11y_name = strdup(name);
  self->a11y_path = strdup(path);
  if (self->a11y_name && self->a11y_path) return;
  free(self->a11y_name);
  self->a11y_name = NULL;
}

static const struct gtk_surface1_interface surface_interface = {
    .set_dbus_properties = handle_set_dbus_properties,
    .set_modal = handle_set_modal,
    .unset_modal = handle_unset_modal,
    .present = handle_present,
    .request_focus = handle_startup_id,
    .release = zn_protocol_handle_destroy,
    .titlebar_gesture = handle_titlebar_gesture,
    .set_a11y_properties = handle_set_a11y_properties,
};

static void
handle_get_gtk_surface(struct wl_client *client, struct wl_resource *shell,
    uint32_t id, struct wl_resource *surface)
{
  struct zn_gtk_surface *self = zalloc(sizeof *self);
  if (self == NULL) {
    wl_client_post_no_memory(client);
    return;
  }
  if (!zn_protocol_create_resource(client, &gtk_surface1_interface,
          wl_resource_get_version(shell), id, &surface_interface, self,
          handle_gtk_surface_resource_destroy)) {
    free(self);
    return;
  }
  self->surface = wlr_surface_from_resource(surface);
  self->surface_destroy_listener.notify = zn_gtk_surface_handle_surface_destroy;
  wl_signal_add(
      &self->surface->events.destroy, &self->surface_destroy_listener);
  wl_list_insert(&gtk_surface_list, &self->link);
}

static void
handle_system_bell(struct wl_client *client, struct wl_resource *shell,
    struct wl_resource *resource)
{
  UNUSED(client);
  UNUSED(shell);
  struct zn_gtk_surface *self =
      resource ? wl_resource_get_user_data(resource) : NULL;
  zn_bell_ring(self ? self->surface : NULL);
}

static const struct gtk_shell1_interface interface = {
    .get_gtk_surface = handle_get_gtk_surface,
    .set_startup_id = handle_startup_id,
    .system_bell = handle_system_bell,
    .notify_launch = handle_startup_id,
};

static void
bind(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
  UNUSED(data);
  struct wl_resource *resource = zn_protocol_create_resource(
      client, &gtk_shell1_interface, version, id, &interface, NULL, NULL);
  if (resource) gtk_shell1_send_capabilities(resource, 0);
}

void
zn_gtk_shell_init(struct wl_display *display)
{
  wl_list_init(&gtk_surface_list);
  wl_global_create(display, &gtk_shell1_interface, VERSION, NULL, bind);
}
