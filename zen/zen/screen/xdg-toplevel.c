#include "zen/screen/xdg-toplevel.h"

#include <zen-common.h>

#include "zen/screen/cursor-grab/move.h"
#include "zen/screen/cursor-grab/resize.h"
#include "zen/screen/xdg-popup.h"
#include "zen/server.h"
#include "zen/view.h"

static void zn_xdg_toplevel_destroy(struct zn_xdg_toplevel *self);

static struct wlr_surface *
zn_xdg_toplevel_view_impl_get_wlr_surface_at(struct zn_view *view,
    double view_sx, double view_sy, double *surface_x, double *surface_y)
{
  struct zn_xdg_toplevel *self = view->user_data;

  return wlr_xdg_surface_surface_at(
      self->wlr_xdg_toplevel->base, view_sx, view_sy, surface_x, surface_y);
}

static void
zn_xdg_toplevel_view_impl_get_window_geom(
    struct zn_view *view, struct wlr_box *box)
{
  struct zn_xdg_toplevel *self = view->user_data;
  wlr_xdg_surface_get_geometry(self->wlr_xdg_toplevel->base, box);
}

static uint32_t
zn_xdg_toplevel_view_impl_get_current_configure_serial(struct zn_view *view)
{
  struct zn_xdg_toplevel *self = view->user_data;
  return self->wlr_xdg_toplevel->base->current.configure_serial;
}

static uint32_t
zn_xdg_toplevel_view_impl_set_size(
    struct zn_view *view, double width, double height)
{
  struct zn_xdg_toplevel *self = view->user_data;

  return wlr_xdg_toplevel_set_size(self->wlr_xdg_toplevel->base, width, height);
}

static uint32_t
zn_xdg_toplevel_view_impl_set_fullscreen(struct zn_view *view, bool fullscreen)
{
  struct zn_xdg_toplevel *self = view->user_data;
  return wlr_xdg_toplevel_set_fullscreen(
      self->wlr_xdg_toplevel->base, fullscreen);
}

static uint32_t
zn_xdg_toplevel_view_impl_set_maximized(struct zn_view *view, bool maximized)
{
  struct zn_xdg_toplevel *self = view->user_data;

  return wlr_xdg_toplevel_set_maximized(
      self->wlr_xdg_toplevel->base, maximized);
}

static void
zn_xdg_toplevel_view_impl_set_activated(struct zn_view *view, bool activated)
{
  struct zn_xdg_toplevel *self = view->user_data;

  wlr_xdg_toplevel_set_activated(self->wlr_xdg_toplevel->base, activated);
}

static uint32_t
zn_xdg_toplevel_view_impl_schedule_configure(struct zn_view *view)
{
  struct zn_xdg_toplevel *self = view->user_data;

  return wlr_xdg_surface_schedule_configure(self->wlr_xdg_toplevel->base);
}

void
zn_xdg_toplevel_view_impl_close_popups(struct zn_view *view)
{
  struct zn_xdg_toplevel *self = view->user_data;
  struct wlr_xdg_popup *popup, *tmp;
  wl_list_for_each_safe (
      popup, tmp, &self->wlr_xdg_toplevel->base->popups, link) {
    wlr_xdg_popup_destroy(popup->base);
  }
}

void
zn_xdg_toplevel_view_impl_for_each_popup_surface(
    struct zn_view *view, wlr_surface_iterator_func_t iterator, void *user_data)
{
  struct zn_xdg_toplevel *self = view->user_data;

  wlr_xdg_surface_for_each_popup_surface(
      self->wlr_xdg_toplevel->base, iterator, user_data);
}

static const char *
zn_xdg_toplevel_view_impl_get_app_id(struct zn_view *view)
{
  struct zn_xdg_toplevel *self = view->user_data;
  return self->wlr_xdg_toplevel->app_id;
}

static void
zn_xdg_toplevel_view_impl_close(struct zn_view *view)
{
  struct zn_xdg_toplevel *self = view->user_data;
  wlr_xdg_toplevel_send_close(self->wlr_xdg_toplevel->base);
}

static const char *
zn_xdg_toplevel_view_impl_get_title(struct zn_view *view)
{
  struct zn_xdg_toplevel *self = view->user_data;
  return self->wlr_xdg_toplevel->title;
}

static void
zn_xdg_toplevel_view_impl_get_min_size(
    struct zn_view *view, uint32_t *width, uint32_t *height)
{
  struct zn_xdg_toplevel *self = view->user_data;
  *width = self->wlr_xdg_toplevel->current.min_width;
  *height = self->wlr_xdg_toplevel->current.min_height;
}

static struct wlr_surface *
zn_xdg_toplevel_view_impl_get_parent(struct zn_view *view)
{
  struct zn_xdg_toplevel *self = view->user_data;
  struct wlr_xdg_surface *parent = self->wlr_xdg_toplevel->parent;
  return parent ? parent->surface : NULL;
}

static const struct zn_view_interface zn_xdg_toplevel_view_impl = {
    .get_parent = zn_xdg_toplevel_view_impl_get_parent,
    .get_wlr_surface_at = zn_xdg_toplevel_view_impl_get_wlr_surface_at,
    .get_window_geom = zn_xdg_toplevel_view_impl_get_window_geom,
    .get_current_configure_serial =
        zn_xdg_toplevel_view_impl_get_current_configure_serial,
    .set_size = zn_xdg_toplevel_view_impl_set_size,
    .set_maximized = zn_xdg_toplevel_view_impl_set_maximized,
    .set_fullscreen = zn_xdg_toplevel_view_impl_set_fullscreen,
    .set_activated = zn_xdg_toplevel_view_impl_set_activated,
    .schedule_configure = zn_xdg_toplevel_view_impl_schedule_configure,
    .close_popups = zn_xdg_toplevel_view_impl_close_popups,
    .get_app_id = zn_xdg_toplevel_view_impl_get_app_id,
    .get_min_size = zn_xdg_toplevel_view_impl_get_min_size,
    .get_title = zn_xdg_toplevel_view_impl_get_title,
    .close = zn_xdg_toplevel_view_impl_close,
    .for_each_popup_surface = zn_xdg_toplevel_view_impl_for_each_popup_surface,
};

static void
zn_xdg_toplevel_view_handle_move(struct wl_listener *listener, void *data)
{
  // FIXME: pointer/button/serial validation
  UNUSED(data);
  struct zn_xdg_toplevel *self = zn_container_of(listener, self, move_listener);
  struct zn_server *server = zn_server_get_singleton();

  if (server->display_system == ZN_DISPLAY_SYSTEM_IMMERSIVE &&
      self->view->floating.placed) {
    wl_signal_emit(&self->view->events.floating_move_request, NULL);
    return;
  }

  zn_move_cursor_grab_start(server->scene->cursor, self->view);
}

static void
zn_xdg_toplevel_view_handle_resize(struct wl_listener *listener, void *data)
{
  struct zn_xdg_toplevel *self =
      zn_container_of(listener, self, resize_listener);
  struct wlr_xdg_toplevel_resize_event *event = data;
  struct zn_server *server = zn_server_get_singleton();

  if (self->view == NULL ||
      zn_shell_request_resize(server->shell, self->view, event->edges))
    return;
  zn_resize_cursor_grab_start(server->scene->cursor, self->view, event->edges);
}

static void
zn_xdg_toplevel_view_handle_fullscreen(struct wl_listener *listener, void *data)
{
  struct zn_xdg_toplevel *self =
      zn_container_of(listener, self, fullscreen_listener);
  struct wlr_xdg_toplevel_set_fullscreen_event *event = data;

  // before the window is up, the request waits in requested.fullscreen
  // (taken on map)
  if (self->view) {
    bool fullscreen = event->fullscreen;
    wl_signal_emit(&self->view->events.fullscreen_request, &fullscreen);
  }
}

static void
zn_xdg_toplevel_view_handle_maximize(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_xdg_toplevel *self =
      zn_container_of(listener, self, maximize_listener);

  if (self->view == NULL) return;
  bool maximized = self->wlr_xdg_toplevel->requested.maximized;
  struct zn_server *server = zn_server_get_singleton();
  if (server->display_system == ZN_DISPLAY_SYSTEM_IMMERSIVE &&
      self->view->floating.placed && server->shell) {
    zn_shell_request_maximize(server->shell, self->view, maximized);
  } else {
    zn_view_set_maximized(self->view, maximized);
  }
}

static void
zn_xdg_toplevel_view_handle_minimize(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_xdg_toplevel *self =
      zn_container_of(listener, self, minimize_listener);
  struct zn_server *server = zn_server_get_singleton();
  if (self->view && server->shell)
    zn_shell_request_minimize(server->shell, self->view);
}

static void
zn_xdg_toplevel_handle_map(struct wl_listener *listener, void *data)
{
  UNUSED(data);

  struct zn_server *server = zn_server_get_singleton();
  struct zn_xdg_toplevel *self = zn_container_of(listener, self, map_listener);

  if (!zn_assert(self->view == NULL, "xdg toplevel has already mapped")) {
    return;
  }

  self->view = zn_view_create(
      self->wlr_xdg_toplevel->base->surface, &zn_xdg_toplevel_view_impl, self);
  zn_scene_new_view(server->scene, self->view);

  // an app that starts fullscreen (a game, a slideshow) opens in theatre
  if (self->view && self->wlr_xdg_toplevel->requested.fullscreen) {
    bool fullscreen = true;
    wl_signal_emit(&self->view->events.fullscreen_request, &fullscreen);
  } else if (self->wlr_xdg_toplevel->requested.maximized) {
    zn_xdg_toplevel_view_handle_maximize(&self->maximize_listener, NULL);
  }
}

static void
zn_xdg_toplevel_handle_unmap(struct wl_listener *listener, void *data)
{
  UNUSED(data);

  struct zn_xdg_toplevel *self =
      zn_container_of(listener, self, unmap_listener);

  if (!zn_assert(self->view, "xdg toplevel has not mapped yet")) {
    return;
  }

  zn_view_destroy(self->view);
  self->view = NULL;
}

static void
zn_xdg_toplevel_handle_xdg_surface_destroy(
    struct wl_listener *listener, void *data)
{
  UNUSED(data);

  struct zn_xdg_toplevel *self =
      zn_container_of(listener, self, wlr_xdg_surface_destroy_listener);

  zn_xdg_toplevel_destroy(self);
}

static void
zn_xdg_toplevel_handle_xdg_surface_new_popup(
    struct wl_listener *listener, void *data)
{
  struct zn_xdg_toplevel *self =
      zn_container_of(listener, self, wlr_xdg_surface_new_popup_listener);
  struct wlr_xdg_popup *wlr_xdg_popup = data;
  zn_xdg_popup_create(wlr_xdg_popup, self);
}

struct zn_xdg_toplevel *
zn_xdg_toplevel_create(struct wlr_xdg_toplevel *toplevel)
{
  struct zn_xdg_toplevel *self;

  self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    goto err;
  }

  self->wlr_xdg_toplevel = toplevel;
  self->view = NULL;

  self->wlr_xdg_surface_destroy_listener.notify =
      zn_xdg_toplevel_handle_xdg_surface_destroy;
  wl_signal_add(
      &toplevel->base->events.destroy, &self->wlr_xdg_surface_destroy_listener);

  self->wlr_xdg_surface_new_popup_listener.notify =
      zn_xdg_toplevel_handle_xdg_surface_new_popup;
  wl_signal_add(&toplevel->base->events.new_popup,
      &self->wlr_xdg_surface_new_popup_listener);

  self->map_listener.notify = zn_xdg_toplevel_handle_map;
  wl_signal_add(&toplevel->base->events.map, &self->map_listener);

  self->unmap_listener.notify = zn_xdg_toplevel_handle_unmap;
  wl_signal_add(&toplevel->base->events.unmap, &self->unmap_listener);

  self->move_listener.notify = zn_xdg_toplevel_view_handle_move;
  wl_signal_add(&toplevel->events.request_move, &self->move_listener);

  self->resize_listener.notify = zn_xdg_toplevel_view_handle_resize;
  wl_signal_add(&toplevel->events.request_resize, &self->resize_listener);

  self->maximize_listener.notify = zn_xdg_toplevel_view_handle_maximize;
  wl_signal_add(&toplevel->events.request_maximize, &self->maximize_listener);

  self->minimize_listener.notify = zn_xdg_toplevel_view_handle_minimize;
  wl_signal_add(&toplevel->events.request_minimize, &self->minimize_listener);

  self->fullscreen_listener.notify = zn_xdg_toplevel_view_handle_fullscreen;
  wl_signal_add(
      &toplevel->events.request_fullscreen, &self->fullscreen_listener);

  return self;

err:
  return NULL;
}

static void
zn_xdg_toplevel_destroy(struct zn_xdg_toplevel *self)
{
  wl_list_remove(&self->unmap_listener.link);
  wl_list_remove(&self->map_listener.link);
  wl_list_remove(&self->move_listener.link);
  wl_list_remove(&self->resize_listener.link);
  wl_list_remove(&self->maximize_listener.link);
  wl_list_remove(&self->minimize_listener.link);
  wl_list_remove(&self->fullscreen_listener.link);
  wl_list_remove(&self->wlr_xdg_surface_new_popup_listener.link);
  wl_list_remove(&self->wlr_xdg_surface_destroy_listener.link);
  if (self->view) zn_view_destroy(self->view);
  free(self);
}
