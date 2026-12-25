#include "zen/protocols/windows.h"

#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/edges.h>
#include <xdg-dialog-v1-protocol.h>
#include <zen-common.h>

#include "picture.h"
#include "zen/protocols.h"
#include "zen/screen/xwayland.h"
#include "zen/server.h"
#include "zen/view.h"

/* --- xdg_wm_dialog_v1: which dialogs are modal ----------------------------- */

struct zn_xdg_dialog {
  struct wlr_xdg_surface *xdg_surface;  // null once that is gone
  bool modal;
  struct wl_list link;  // zn_xdg_dialog_list
  struct wl_listener xdg_surface_destroy_listener;
};

static struct wl_list zn_xdg_dialog_list = {
    &zn_xdg_dialog_list, &zn_xdg_dialog_list};

static void
zn_xdg_dialog_handle_xdg_surface_destroy(
    struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_xdg_dialog *self =
      zn_container_of(listener, self, xdg_surface_destroy_listener);
  self->xdg_surface = NULL;
  wl_list_remove(&self->xdg_surface_destroy_listener.link);
  wl_list_init(&self->xdg_surface_destroy_listener.link);
}

static void
zn_xdg_dialog_handle_resource_destroy(struct wl_resource *resource)
{
  struct zn_xdg_dialog *self = wl_resource_get_user_data(resource);
  wl_list_remove(&self->xdg_surface_destroy_listener.link);
  wl_list_remove(&self->link);
  free(self);
}

static void
zn_protocol_destroy(struct wl_client *client, struct wl_resource *resource)
{
  UNUSED(client);
  wl_resource_destroy(resource);
}

static void
zn_xdg_dialog_set_modal(struct wl_client *client, struct wl_resource *resource)
{
  UNUSED(client);
  struct zn_xdg_dialog *self = wl_resource_get_user_data(resource);
  self->modal = true;
}

static void
zn_xdg_dialog_unset_modal(
    struct wl_client *client, struct wl_resource *resource)
{
  UNUSED(client);
  struct zn_xdg_dialog *self = wl_resource_get_user_data(resource);
  self->modal = false;
}

static const struct xdg_dialog_v1_interface zn_xdg_dialog_implementation = {
    .destroy = zn_protocol_destroy,
    .set_modal = zn_xdg_dialog_set_modal,
    .unset_modal = zn_xdg_dialog_unset_modal,
};

static void
zn_xdg_wm_dialog_get_xdg_dialog(struct wl_client *client,
    struct wl_resource *resource, uint32_t id, struct wl_resource *toplevel)
{
  struct wlr_xdg_surface *xdg_surface =
      wlr_xdg_surface_from_toplevel_resource(toplevel);
  struct zn_xdg_dialog *self;
  wl_list_for_each (self, &zn_xdg_dialog_list, link) {
    if (xdg_surface && self->xdg_surface == xdg_surface) {
      wl_resource_post_error(resource, XDG_WM_DIALOG_V1_ERROR_ALREADY_USED,
          "this xdg_toplevel has an xdg_dialog_v1 already");
      return;
    }
  }

  self = zalloc(sizeof *self);
  struct wl_resource *dialog =
      wl_resource_create(client, &xdg_dialog_v1_interface, 1, id);
  if (self == NULL || dialog == NULL) {
    if (dialog) wl_resource_destroy(dialog);
    free(self);
    wl_client_post_no_memory(client);
    return;
  }
  self->xdg_surface = xdg_surface;
  self->xdg_surface_destroy_listener.notify =
      zn_xdg_dialog_handle_xdg_surface_destroy;
  wl_list_init(&self->xdg_surface_destroy_listener.link);
  if (xdg_surface)
    wl_signal_add(
        &xdg_surface->events.destroy, &self->xdg_surface_destroy_listener);
  wl_list_insert(&zn_xdg_dialog_list, &self->link);
  wl_resource_set_implementation(dialog, &zn_xdg_dialog_implementation, self,
      zn_xdg_dialog_handle_resource_destroy);
}

static const struct xdg_wm_dialog_v1_interface
    zn_xdg_wm_dialog_implementation = {
        .destroy = zn_protocol_destroy,
        .get_xdg_dialog = zn_xdg_wm_dialog_get_xdg_dialog,
};

static void
zn_xdg_wm_dialog_bind(
    struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
  UNUSED(data);
  struct wl_resource *resource =
      wl_resource_create(client, &xdg_wm_dialog_v1_interface, version, id);
  if (resource == NULL) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(
      resource, &zn_xdg_wm_dialog_implementation, NULL, NULL);
}

bool
zn_view_is_modal(struct zn_view *view)
{
  struct zn_xdg_dialog *dialog;
  wl_list_for_each (dialog, &zn_xdg_dialog_list, link) {
    if (dialog->xdg_surface && dialog->xdg_surface->surface == view->surface)
      return dialog->modal;
  }
  return zn_gtk_surface_is_modal(view->surface) ||
         zn_xwayland_view_is_modal(view);
}

static struct wlr_xdg_surface *
zn_view_get_xdg_toplevel(struct zn_view *view)
{
  if (!wlr_surface_is_xdg_surface(view->surface)) return NULL;
  struct wlr_xdg_surface *xdg_surface =
      wlr_xdg_surface_from_wlr_surface(view->surface);
  return xdg_surface->role == WLR_XDG_SURFACE_ROLE_TOPLEVEL ? xdg_surface
                                                            : NULL;
}

void
zn_view_set_tiled(struct zn_view *view, bool tiled)
{
  struct wlr_xdg_surface *xdg_surface = zn_view_get_xdg_toplevel(view);
  uint32_t all = WLR_EDGE_LEFT | WLR_EDGE_RIGHT | WLR_EDGE_TOP |
                 WLR_EDGE_BOTTOM;
  if (xdg_surface) wlr_xdg_toplevel_set_tiled(xdg_surface, tiled ? all : 0);
}

bool
zn_view_has_fixed_size(struct zn_view *view)
{
  struct wlr_xdg_surface *xdg_surface = zn_view_get_xdg_toplevel(view);
  if (xdg_surface == NULL) return zn_xwayland_view_has_fixed_size(view);
  struct wlr_xdg_toplevel_state *state = &xdg_surface->toplevel->current;
  return state->min_width > 0 && state->min_width == state->max_width &&
         state->min_height > 0 && state->min_height == state->max_height;
}

void
zn_view_ping(struct zn_view *view)
{
  struct wlr_xdg_surface *xdg_surface = zn_view_get_xdg_toplevel(view);
  if (xdg_surface == NULL) {
    zn_xwayland_view_ping(view);
    return;
  }
  // wlroots would give up waiting; an answer that comes later is one, too
  xdg_surface->client->shell->ping_timeout = 24 * 3600 * 1000;
  wlr_xdg_surface_ping(xdg_surface);
}

bool
zn_view_is_pinged(struct zn_view *view)
{
  struct wlr_xdg_surface *xdg_surface = zn_view_get_xdg_toplevel(view);
  return xdg_surface ? xdg_surface->client->ping_serial != 0
                     : zn_xwayland_view_is_pinged(view);
}

/** Windows as other programs see and steer them. */
void
zn_protocols_init_windows(struct zn_server *server)
{
  wl_global_create(server->display, &xdg_wm_dialog_v1_interface, 1, NULL,
      zn_xdg_wm_dialog_bind);
}
