#include "zen/screen/xwayland.h"

#include <wlr/xwayland.h>
#include <xwayland/xwm.h>
#include <zen-common.h>

#include "zen/scene.h"
#include "zen/screen/cursor-grab/resize.h"
#include "zen/server.h"
#include "zen/view-child.h"
#include "zen/view.h"

// every X window we know of, newest last
static struct wl_list zn_xwayland_view_list = {
    &zn_xwayland_view_list, &zn_xwayland_view_list};

// the ordinary X window that last had the keyboard: an override-redirect
// window with no parent (most menus) belongs to it
static struct zn_xwayland_view *zn_xwayland_last_active = NULL;

static void zn_xwayland_view_destroy(struct zn_xwayland_view *self);

/** Where an override-redirect window sits inside its owner, in pixels. */
static void
zn_xwayland_offset(struct zn_xwayland_view *child, int *dx, int *dy)
{
  *dx = child->xsurface->x - child->owner->xsurface->x;
  *dy = child->xsurface->y - child->owner->xsurface->y;
}

/* ---- override-redirect windows: children of their owner ---------------- */

static void
zn_xwayland_child_impl_get_toplevel_coords(struct zn_view_child *child,
    double child_sx, double child_sy, double *toplevel_sx, double *toplevel_sy)
{
  struct zn_xwayland_view *self = child->user_data;
  int dx = 0, dy = 0;
  if (self->owner) zn_xwayland_offset(self, &dx, &dy);
  *toplevel_sx = dx + child_sx;
  *toplevel_sy = dy + child_sy;
}

static const struct zn_view_child_interface zn_xwayland_child_impl = {
    .get_toplevel_coords = zn_xwayland_child_impl_get_toplevel_coords,
};

/** The ordinary, mapped X window an override-redirect one is drawn with. */
static struct zn_xwayland_view *
zn_xwayland_find_owner(struct zn_xwayland_view *self)
{
  for (struct wlr_xwayland_surface *parent = self->xsurface->parent; parent;
       parent = parent->parent) {
    struct zn_xwayland_view *candidate = parent->data;
    if (candidate == NULL) continue;
    if (candidate->view) return candidate;
    if (candidate->owner && candidate->owner->view) return candidate->owner;
  }
  if (zn_xwayland_last_active && zn_xwayland_last_active->view)
    return zn_xwayland_last_active;
  // no clue: the newest ordinary X window
  struct zn_xwayland_view *candidate;
  wl_list_for_each_reverse (candidate, &zn_xwayland_view_list, link) {
    if (candidate->view) return candidate;
  }
  return NULL;
}

static void
zn_xwayland_detach_child(struct zn_xwayland_view *self)
{
  if (self->view_child) zn_view_child_destroy(self->view_child);
  self->view_child = NULL;
  self->owner = NULL;
}

/** Its children go when an ordinary window does (they need its zn_view). */
static void
zn_xwayland_detach_children_of(struct zn_xwayland_view *owner)
{
  struct zn_xwayland_view *other;
  wl_list_for_each (other, &zn_xwayland_view_list, link) {
    if (other->owner == owner) zn_xwayland_detach_child(other);
  }
}

/* ---- ordinary windows: zn_view -------------------------------------------- */

static struct wlr_surface *
zn_xwayland_view_impl_get_wlr_surface_at(struct zn_view *view,
    double view_sx, double view_sy, double *surface_x, double *surface_y)
{
  struct zn_xwayland_view *self = view->user_data;

  // menus first, newest on top
  struct zn_xwayland_view *child;
  wl_list_for_each_reverse (child, &zn_xwayland_view_list, link) {
    if (child->owner != self || child->view_child == NULL) continue;
    int dx, dy;
    zn_xwayland_offset(child, &dx, &dy);
    struct wlr_surface *hit = wlr_surface_surface_at(child->xsurface->surface,
        view_sx - dx, view_sy - dy, surface_x, surface_y);
    if (hit) return hit;
  }

  if (self->xsurface->surface == NULL) return NULL;
  return wlr_surface_surface_at(
      self->xsurface->surface, view_sx, view_sy, surface_x, surface_y);
}

static void
zn_xwayland_view_impl_get_window_geom(struct zn_view *view, struct wlr_box *box)
{
  struct zn_xwayland_view *self = view->user_data;
  box->x = 0;
  box->y = 0;
  box->width = self->xsurface->width;
  box->height = self->xsurface->height;
  if (self->xsurface->surface) {
    // what the app actually drew, if it hasn't caught up with a resize yet
    box->width = self->xsurface->surface->current.width;
    box->height = self->xsurface->surface->current.height;
  }
}

static uint32_t
zn_xwayland_view_impl_get_current_configure_serial(struct zn_view *view)
{
  struct zn_xwayland_view *self = view->user_data;
  return self->serial;
}

static uint32_t
zn_xwayland_view_impl_set_size(struct zn_view *view, double width, double height)
{
  struct zn_xwayland_view *self = view->user_data;
  if (width < 1) width = 1;
  if (height < 1) height = 1;
  wlr_xwayland_surface_configure(self->xsurface, self->xsurface->x,
      self->xsurface->y, (uint16_t)width, (uint16_t)height);
  return ++self->serial;
}

static uint32_t
zn_xwayland_view_impl_set_maximized(struct zn_view *view, bool maximized)
{
  struct zn_xwayland_view *self = view->user_data;
  wlr_xwayland_surface_set_maximized(self->xsurface, maximized);
  return ++self->serial;
}

static uint32_t
zn_xwayland_view_impl_set_fullscreen(struct zn_view *view, bool fullscreen)
{
  struct zn_xwayland_view *self = view->user_data;
  wlr_xwayland_surface_set_fullscreen(self->xsurface, fullscreen);
  return ++self->serial;
}

static void
zn_xwayland_view_impl_set_activated(struct zn_view *view, bool activated)
{
  struct zn_xwayland_view *self = view->user_data;
  wlr_xwayland_surface_activate(self->xsurface, activated);
  if (activated) {
    wlr_xwayland_surface_restack(self->xsurface, NULL, XCB_STACK_MODE_ABOVE);
    zn_xwayland_last_active = self;
  }
}

static uint32_t
zn_xwayland_view_impl_schedule_configure(struct zn_view *view)
{
  struct zn_xwayland_view *self = view->user_data;
  return ++self->serial;
}

static void
zn_xwayland_view_impl_close_popups(struct zn_view *view)
{
  UNUSED(view);  // X apps close their own menus
}

static void
zn_xwayland_view_impl_for_each_popup_surface(
    struct zn_view *view, wlr_surface_iterator_func_t iterator, void *user_data)
{
  struct zn_xwayland_view *self = view->user_data;
  struct zn_xwayland_view *child;
  wl_list_for_each (child, &zn_xwayland_view_list, link) {
    if (child->owner != self || child->view_child == NULL) continue;
    int dx, dy;
    zn_xwayland_offset(child, &dx, &dy);
    iterator(child->xsurface->surface, dx, dy, user_data);
  }
}

static const char *
zn_xwayland_view_impl_get_app_id(struct zn_view *view)
{
  struct zn_xwayland_view *self = view->user_data;
  return self->xsurface->class;
}

static const char *
zn_xwayland_view_impl_get_title(struct zn_view *view)
{
  struct zn_xwayland_view *self = view->user_data;
  return self->xsurface->title;
}

static void
zn_xwayland_view_impl_get_min_size(
    struct zn_view *view, uint32_t *width, uint32_t *height)
{
  struct zn_xwayland_view *self = view->user_data;
  struct wlr_xwayland_surface_size_hints *hints = self->xsurface->size_hints;
  *width = hints && hints->min_width > 0 ? (uint32_t)hints->min_width : 0;
  *height = hints && hints->min_height > 0 ? (uint32_t)hints->min_height : 0;
}

static void
zn_xwayland_view_impl_close(struct zn_view *view)
{
  struct zn_xwayland_view *self = view->user_data;
  wlr_xwayland_surface_close(self->xsurface);
}

static struct wlr_surface *
zn_xwayland_view_impl_get_parent(struct zn_view *view)
{
  struct zn_xwayland_view *self = view->user_data;
  return self->xsurface->parent ? self->xsurface->parent->surface : NULL;
}

static const struct zn_view_interface zn_xwayland_view_impl = {
    .get_parent = zn_xwayland_view_impl_get_parent,
    .get_wlr_surface_at = zn_xwayland_view_impl_get_wlr_surface_at,
    .get_window_geom = zn_xwayland_view_impl_get_window_geom,
    .get_current_configure_serial =
        zn_xwayland_view_impl_get_current_configure_serial,
    .set_size = zn_xwayland_view_impl_set_size,
    .set_maximized = zn_xwayland_view_impl_set_maximized,
    .set_fullscreen = zn_xwayland_view_impl_set_fullscreen,
    .set_activated = zn_xwayland_view_impl_set_activated,
    .schedule_configure = zn_xwayland_view_impl_schedule_configure,
    .close_popups = zn_xwayland_view_impl_close_popups,
    .for_each_popup_surface = zn_xwayland_view_impl_for_each_popup_surface,
    .get_app_id = zn_xwayland_view_impl_get_app_id,
    .get_title = zn_xwayland_view_impl_get_title,
    .get_min_size = zn_xwayland_view_impl_get_min_size,
    .close = zn_xwayland_view_impl_close,
};

/** NULL if it isn't an X11 window. */
static struct wlr_xwayland_surface *
zn_xwayland_view_get_xsurface(struct zn_view *view)
{
  if (view == NULL || view->impl != &zn_xwayland_view_impl) return NULL;
  struct zn_xwayland_view *self = view->user_data;
  return self->xsurface;
}

bool
zn_xwayland_view_get_x11(struct zn_view *view, int *pid, uint32_t *xid)
{
  struct wlr_xwayland_surface *xsurface = zn_xwayland_view_get_xsurface(view);
  if (xsurface == NULL) return false;
  *pid = xsurface->pid;
  *xid = xsurface->window_id;
  return true;
}

bool
zn_xwayland_view_is_modal(struct zn_view *view)
{
  struct wlr_xwayland_surface *xsurface = zn_xwayland_view_get_xsurface(view);
  return xsurface && xsurface->modal;
}

bool
zn_xwayland_view_has_fixed_size(struct zn_view *view)
{
  struct wlr_xwayland_surface *xsurface = zn_xwayland_view_get_xsurface(view);
  struct wlr_xwayland_surface_size_hints *hints =
      xsurface ? xsurface->size_hints : NULL;
  return hints && hints->min_width > 0 && hints->min_height > 0 &&
         hints->min_width == hints->max_width &&
         hints->min_height == hints->max_height;
}

bool
zn_xwayland_view_takes_keyboard(struct zn_view *view)
{
  struct wlr_xwayland_surface *xsurface = zn_xwayland_view_get_xsurface(view);
  return xsurface == NULL || wlr_xwayland_icccm_input_model(xsurface) !=
                                 WLR_ICCCM_INPUT_MODEL_NONE;
}

bool
zn_xwayland_view_wants_focus(struct zn_view *view)
{
  struct wlr_xwayland_surface *xsurface = zn_xwayland_view_get_xsurface(view);
  return xsurface == NULL || wlr_xwayland_or_surface_wants_focus(xsurface);
}

void
zn_xwayland_view_set_minimized(struct zn_view *view, bool minimized)
{
  struct wlr_xwayland_surface *xsurface = zn_xwayland_view_get_xsurface(view);
  if (xsurface) wlr_xwayland_surface_set_minimized(xsurface, minimized);
}

void
zn_xwayland_view_ping(struct zn_view *view)
{
  struct wlr_xwayland_surface *xsurface = zn_xwayland_view_get_xsurface(view);
  // only one that says it answers: xterm takes any such message for "close"
  for (size_t i = 0; xsurface && i < xsurface->protocols_len; ++i) {
    if (xsurface->protocols[i] == xsurface->xwm->atoms[NET_WM_PING]) {
      wlr_xwayland_surface_ping(xsurface);
      return;
    }
  }
}

bool
zn_xwayland_view_is_pinged(struct zn_view *view)
{
  struct wlr_xwayland_surface *xsurface = zn_xwayland_view_get_xsurface(view);
  if (xsurface == NULL) return false;
  struct zn_xwayland_view *self = view->user_data;
  if (self->ping_lost) {  // wlroots gave up; a late answer is one, too
    self->ping_lost = false;
    wlr_xwayland_surface_ping(xsurface);
  }
  return xsurface->pinging;
}

/* ---- X events ---------------------------------------------------------- */

static void
zn_xwayland_view_handle_request_maximize(
    struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_xwayland_view *self =
      zn_container_of(listener, self, request_maximize_listener);

  if (self->view) {
    bool maximized =
        self->xsurface->maximized_vert || self->xsurface->maximized_horz;
    struct zn_server *server = zn_server_get_singleton();
    if (server->display_system == ZN_DISPLAY_SYSTEM_IMMERSIVE &&
        self->view->floating.placed && server->shell) {
      zn_shell_request_maximize(server->shell, self->view, maximized);
    } else {
      zn_view_set_maximized(self->view, maximized);
    }
  }
}

static void
zn_xwayland_view_handle_map(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_xwayland_view *self = zn_container_of(listener, self, map_listener);
  struct zn_server *server = zn_server_get_singleton();
  struct wlr_xwayland_surface *xsurface = self->xsurface;

  if (xsurface->surface == NULL || self->view || self->view_child) return;

  if (xsurface->override_redirect) {
    self->owner = zn_xwayland_find_owner(self);
    if (self->owner == NULL) return;  // nothing to draw it with
    self->view_child = zn_view_child_create(xsurface->surface,
        self->owner->view, &zn_xwayland_child_impl, self);
    return;
  }

  self->view = zn_view_create(xsurface->surface, &zn_xwayland_view_impl, self);
  if (self->view == NULL) return;
  zn_scene_new_view(server->scene, self->view);

  // a game or player that starts fullscreen opens in theatre
  if (self->view && xsurface->fullscreen) {
    bool fullscreen = true;
    wl_signal_emit(&self->view->events.fullscreen_request, &fullscreen);
  } else if (xsurface->maximized_vert && xsurface->maximized_horz) {
    zn_xwayland_view_handle_request_maximize(
        &self->request_maximize_listener, NULL);
  }
}

static void
zn_xwayland_view_handle_unmap(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_xwayland_view *self =
      zn_container_of(listener, self, unmap_listener);

  zn_xwayland_detach_child(self);
  if (self->view) {
    zn_xwayland_detach_children_of(self);
    if (zn_xwayland_last_active == self) zn_xwayland_last_active = NULL;
    zn_view_destroy(self->view);
    self->view = NULL;
  }
}

static void
zn_xwayland_view_handle_request_configure(
    struct wl_listener *listener, void *data)
{
  struct zn_xwayland_view *self =
      zn_container_of(listener, self, request_configure_listener);
  struct wlr_xwayland_surface_configure_event *event = data;

  // X apps place and size themselves; where they float is up to Zen, but
  // the X position matters for where their menus open, so take it as asked
  wlr_xwayland_surface_configure(
      self->xsurface, event->x, event->y, event->width, event->height);
}

static void
zn_xwayland_view_handle_request_move(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_xwayland_view *self =
      zn_container_of(listener, self, request_move_listener);
  struct zn_server *server = zn_server_get_singleton();

  if (self->view && server->display_system == ZN_DISPLAY_SYSTEM_IMMERSIVE &&
      self->view->floating.placed) {
    wl_signal_emit(&self->view->events.floating_move_request, NULL);
  }
}

static void
zn_xwayland_view_handle_request_resize(struct wl_listener *listener, void *data)
{
  struct zn_xwayland_view *self =
      zn_container_of(listener, self, request_resize_listener);
  struct wlr_xwayland_resize_event *event = data;
  struct zn_server *server = zn_server_get_singleton();

  if (self->view &&
      !zn_shell_request_resize(server->shell, self->view, event->edges))
    zn_resize_cursor_grab_start(server->scene->cursor, self->view, event->edges);
}

static void
zn_xwayland_view_handle_request_fullscreen(
    struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_xwayland_view *self =
      zn_container_of(listener, self, request_fullscreen_listener);

  if (self->view) {
    bool fullscreen = self->xsurface->fullscreen;
    wl_signal_emit(&self->view->events.fullscreen_request, &fullscreen);
  }
}

static void
zn_xwayland_view_handle_request_activate(
    struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_xwayland_view *self =
      zn_container_of(listener, self, request_activate_listener);
  struct zn_server *server = zn_server_get_singleton();

  if (self->view) zn_shell_request_activate(server->shell, self->view, NULL);
}

static void
zn_xwayland_view_handle_request_minimize(
    struct wl_listener *listener, void *data)
{
  struct zn_xwayland_view *self =
      zn_container_of(listener, self, request_minimize_listener);
  struct wlr_xwayland_minimize_event *event = data;
  struct zn_shell *shell = zn_server_get_singleton()->shell;

  if (self->view == NULL) return;
  if (event->minimize)
    zn_shell_request_minimize(shell, self->view);
  else
    zn_shell_request_activate(shell, self->view, NULL);
}

static void
zn_xwayland_view_handle_set_hints(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_xwayland_view *self =
      zn_container_of(listener, self, set_hints_listener);
  bool urgent = self->xsurface->hints_urgency != 0;

  if (self->view == NULL || urgent == self->urgent) return;
  self->urgent = urgent;
  zn_shell_set_attention(
      zn_server_get_singleton()->shell, self->view, urgent);
}

static void
zn_xwayland_view_handle_ping_timeout(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_xwayland_view *self =
      zn_container_of(listener, self, ping_timeout_listener);
  self->ping_lost = true;
}

static void
zn_xwayland_view_handle_destroy(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_xwayland_view *self =
      zn_container_of(listener, self, destroy_listener);
  zn_xwayland_view_destroy(self);
}

struct zn_xwayland_view *
zn_xwayland_view_create(struct wlr_xwayland_surface *xsurface)
{
  struct zn_xwayland_view *self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    return NULL;
  }

  self->xsurface = xsurface;
  self->serial = 1;
  xsurface->data = self;
  wl_list_insert(zn_xwayland_view_list.prev, &self->link);

  self->destroy_listener.notify = zn_xwayland_view_handle_destroy;
  wl_signal_add(&xsurface->events.destroy, &self->destroy_listener);
  self->map_listener.notify = zn_xwayland_view_handle_map;
  wl_signal_add(&xsurface->events.map, &self->map_listener);
  self->unmap_listener.notify = zn_xwayland_view_handle_unmap;
  wl_signal_add(&xsurface->events.unmap, &self->unmap_listener);
  self->request_configure_listener.notify =
      zn_xwayland_view_handle_request_configure;
  wl_signal_add(
      &xsurface->events.request_configure, &self->request_configure_listener);
  self->request_move_listener.notify = zn_xwayland_view_handle_request_move;
  wl_signal_add(&xsurface->events.request_move, &self->request_move_listener);
  self->request_resize_listener.notify = zn_xwayland_view_handle_request_resize;
  wl_signal_add(
      &xsurface->events.request_resize, &self->request_resize_listener);
  self->request_maximize_listener.notify =
      zn_xwayland_view_handle_request_maximize;
  wl_signal_add(
      &xsurface->events.request_maximize, &self->request_maximize_listener);
  self->request_fullscreen_listener.notify =
      zn_xwayland_view_handle_request_fullscreen;
  wl_signal_add(&xsurface->events.request_fullscreen,
      &self->request_fullscreen_listener);
  self->request_activate_listener.notify =
      zn_xwayland_view_handle_request_activate;
  wl_signal_add(
      &xsurface->events.request_activate, &self->request_activate_listener);
  self->request_minimize_listener.notify =
      zn_xwayland_view_handle_request_minimize;
  wl_signal_add(
      &xsurface->events.request_minimize, &self->request_minimize_listener);
  self->set_hints_listener.notify = zn_xwayland_view_handle_set_hints;
  wl_signal_add(&xsurface->events.set_hints, &self->set_hints_listener);
  self->ping_timeout_listener.notify = zn_xwayland_view_handle_ping_timeout;
  wl_signal_add(&xsurface->events.ping_timeout, &self->ping_timeout_listener);

  return self;
}

static void
zn_xwayland_view_destroy(struct zn_xwayland_view *self)
{
  zn_xwayland_detach_child(self);
  if (self->view) {
    zn_xwayland_detach_children_of(self);
    zn_view_destroy(self->view);
    self->view = NULL;
  }
  if (zn_xwayland_last_active == self) zn_xwayland_last_active = NULL;
  self->xsurface->data = NULL;
  wl_list_remove(&self->destroy_listener.link);
  wl_list_remove(&self->map_listener.link);
  wl_list_remove(&self->unmap_listener.link);
  wl_list_remove(&self->request_configure_listener.link);
  wl_list_remove(&self->request_move_listener.link);
  wl_list_remove(&self->request_resize_listener.link);
  wl_list_remove(&self->request_maximize_listener.link);
  wl_list_remove(&self->request_fullscreen_listener.link);
  wl_list_remove(&self->request_activate_listener.link);
  wl_list_remove(&self->request_minimize_listener.link);
  wl_list_remove(&self->set_hints_listener.link);
  wl_list_remove(&self->ping_timeout_listener.link);
  wl_list_remove(&self->link);
  free(self);
}
