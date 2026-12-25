#include "zns/view.h"

#include <cglm/affine.h>
#include <cglm/mat4.h>
#include <cglm/quat.h>
#include <cglm/vec3.h>
#include <float.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <linux/input-event-codes.h>
#include <wlr/util/edges.h>
#include <zen-common.h>

#include "zen/board.h"
#include "zen/cursor.h"
#include "zen/input/input-manager.h"
#include "zen/input/seat.h"
#include "zen/scene.h"
#include "zen/screen/xwayland.h"
#include "zen/server.h"
#include "zen/xr-input.h"
#include "zns/frame.h"
#include "zns/places.h"
#include "zns/ray-grab/bar-move.h"
#include "zns/ray-grab/default.h"
#include "zns/ray-grab/picture.h"
#include "zns/ray-grab/view-move.h"
#include "zns/ray-grab/view-resize.h"
#include "zns/tiling.h"
#include "zns/overview.h"
#include "zns/shell.h"

#define BAR_HANDLE_PIXELS 40  // the top bar's grip, from its left end
#define HANDLE_STAYS 0.05f    // meters along an edge
#define PICTURE_PADDING 0.01f // around one in the overview, meters

static bool
zns_view_is_active(struct zns_view *self)
{
  struct zn_server *server = zn_server_get_singleton();
  return server->display_system == ZN_DISPLAY_SYSTEM_IMMERSIVE &&
         self->zn_view->floating.placed && self->zn_view->board != NULL;
}

/**
 * Intersects the ray with the window's plane. u goes left to right and v top
 * to bottom, both 0..1 inside the window; outside values are still returned
 * so drags can continue past the window's edge.
 */
static bool
zns_view_project(struct zns_view *self, vec3 origin, vec3 direction, float *u,
    float *v, float *distance)
{
  struct zn_view *view = self->zn_view;
  float width = view->geometry.size[0], height = view->geometry.size[1];
  if (width <= 0 || height <= 0) return false;

  // into the window's space: origin its top-left corner, x right, y up, z
  // towards the viewer (the transform is a rotation and a translation)
  mat4 inverse;
  vec3 o, d;
  glm_mat4_inv(view->geometry.transform, inverse);
  glm_mat4_mulv3(inverse, origin, 1, o);
  glm_mat4_mulv3(inverse, direction, 0, d);

  float radius = zn_view_get_curve_radius(view);
  float t, x, y;
  if (radius <= 0) {  // flat: the plane z = 0
    if (fabsf(d[2]) < 1e-9f) return false;
    t = -o[2] / d[2];
    if (t < 0) return false;
    x = o[0] + t * d[0];
    y = o[1] + t * d[1];
  } else {
    // bent around a vertical axis at x = center, z = radius (see zna's
    // view.vert): the near half of that cylinder
    float center = width / 2.f;
    float ox = o[0] - center, oz = o[2] - radius;
    float a = d[0] * d[0] + d[2] * d[2];
    if (a < 1e-12f) return false;
    float b = 2 * (d[0] * ox + d[2] * oz);
    float c = ox * ox + oz * oz - radius * radius;
    float discriminant = b * b - 4 * a * c;
    if (discriminant < 0) return false;
    float root = sqrtf(discriminant);
    float candidates[2] = {(-b - root) / (2 * a), (-b + root) / (2 * a)};
    bool found = false;
    for (int i = 0; i < 2 && !found; i++) {
      t = candidates[i];
      if (t < 0) continue;
      float px = ox + t * d[0], pz = oz + t * d[2];
      if (pz >= 0) continue;  // the far half
      x = center + radius * atan2f(px, -pz);  // length along the curve
      y = o[1] + t * d[1];
      found = true;
    }
    if (!found) return false;
  }

  *u = x / width;
  *v = -y / height;
  *distance = t;
  return true;
}

bool
zns_view_is_hit(
    struct zns_view *self, vec3 origin, vec3 direction, float *distance)
{
  float u, v;
  if (!self->zn_view->floating.placed) return false;
  if (!zns_view_project(self, origin, direction, &u, &v, distance)) {
    return false;
  }
  return u >= 0 && u <= 1 && v >= 0 && v <= 1;
}

/**
 * Windows may overlap on their 2D board even when they are apart in VR. The
 * cursor code picks the topmost window at a board position, so make sure
 * the one the ray actually hits is on top.
 */
static void
zns_view_raise_if_hidden(struct zns_view *self, double x, double y)
{
  struct zn_view *top = NULL;
  zn_board_get_surface_at(self->zn_view->board, x, y, NULL, NULL, &top);
  if (top != NULL && top != self->zn_view) {
    zn_view_bring_to_front(self->zn_view);
  }
}

/** The round button at x, y: the nearest, their areas overlap. */
static enum zns_view_part
zns_view_find_button(
    const struct zn_view_floating_layout *layout, float x, float y)
{
  const struct {
    enum zns_view_part part;
    const float *hit;
  } buttons[] = {
      {ZNS_VIEW_PART_MINIMIZE, layout->minimize_hit},
      {ZNS_VIEW_PART_MAXIMIZE, layout->maximize_hit},
      {ZNS_VIEW_PART_CLOSE, layout->close_hit},
      {ZNS_VIEW_PART_ASK, layout->ask_hit},
      {ZNS_VIEW_PART_LOCK, layout->lock_hit},
      {ZNS_VIEW_PART_ABOVE, layout->above_hit},
  };
  enum zns_view_part part = ZNS_VIEW_PART_NONE;
  float nearest = INFINITY;
  for (size_t i = 0; i < sizeof buttons / sizeof buttons[0]; i++) {
    const float *hit = buttons[i].hit;
    if (x < hit[0] || x > hit[2] || y < hit[1] || y > hit[3]) continue;
    float distance = fabsf(x - (hit[0] + hit[2]) / 2.f);
    if (distance >= nearest) continue;
    nearest = distance;
    part = buttons[i].part;
  }
  return part;
}

/**
 * Finds which part of the window the ray hits, and where on the board the
 * hit lands (meaningful for the content, and for drags past its edge).
 */
static enum zns_view_part
zns_view_hit(struct zns_view *self, vec3 origin, vec3 direction,
    float *distance, double *board_x, double *board_y)
{
  struct zn_view *view = self->zn_view;
  float u, v, d;

  if (!zns_view_project(self, origin, direction, &u, &v, &d)) {
    return ZNS_VIEW_PART_NONE;
  }

  struct wlr_fbox fbox;
  zn_view_get_surface_fbox(view, &fbox);
  double sx = u * fbox.width, sy = v * fbox.height;
  if (distance) *distance = d;
  if (board_x) *board_x = fbox.x + sx;
  if (board_y) *board_y = fbox.y + sy;

  // the top bar's left end is its handle (the bar app draws a grip there):
  // drag it to slide the bar up and down
  if (self->is_bar && sx < BAR_HANDLE_PIXELS && sy >= 0 && sy <= fbox.height) {
    return ZNS_VIEW_PART_BAR;
  }

  struct zn_view_floating_layout layout;
  zn_view_get_floating_layout(view, &layout);
  float x = u * view->geometry.size[0];  // meters from the top-left, y down
  float y = v * view->geometry.size[1];
  enum zns_view_part button = zns_view_find_button(&layout, x, y);
  if (zns_overview_has(self)) {  // a picture of it, down to its title
    if (button != ZNS_VIEW_PART_NONE) return button;
    return x > layout.panel[0] - PICTURE_PADDING &&
                   x < layout.panel[2] + PICTURE_PADDING &&
                   y > layout.panel[1] - PICTURE_PADDING &&
                   y < layout.title[3] + PICTURE_PADDING
               ? ZNS_VIEW_PART_PANEL
               : ZNS_VIEW_PART_NONE;
  }

  // Only where the app takes input: its drop shadow lets the ray through,
  // while its open menus (popups) catch it. The frame comes before what an
  // app has around its window, to be resized by.
  double surface_x, surface_y;
  struct wlr_surface *surface =
      view->impl->get_wlr_surface_at(view, sx, sy, &surface_x, &surface_y);
  bool within = layout.panel[0] <= x && x <= layout.panel[2] &&
                layout.panel[1] <= y && y <= layout.panel[3];
  if (surface && (within || surface != view->surface)) {
    return ZNS_VIEW_PART_CONTENT;
  }

  if (button != ZNS_VIEW_PART_NONE) return button;

  if (layout.bar_hit[0] <= x && x <= layout.bar_hit[2] &&
      layout.bar_hit[1] <= y && y <= layout.bar_hit[3]) {
    return ZNS_VIEW_PART_BAR;
  }

  uint32_t edges = zn_view_get_edges_at(view, &layout, x, y);
  if (edges != 0) {
    // what lights up there stays put while the ray only shakes
    float at = edges & (WLR_EDGE_LEFT | WLR_EDGE_RIGHT) ? y : x;
    if (edges != self->hover_edges ||
        fabsf(at - self->hover_at) > HANDLE_STAYS) {
      self->hover_edges = edges;
      self->hover_at = at;
    }
    return ZNS_VIEW_PART_RESIZE;
  }

  if (surface) return ZNS_VIEW_PART_CONTENT;
  return within ? ZNS_VIEW_PART_PANEL : ZNS_VIEW_PART_NONE;
}

static bool
zns_view_node_ray_cast(void *user_data, vec3 origin, vec3 direction,
    mat4 transform, float *distance)
{
  UNUSED(transform);
  struct zns_view *self = user_data;

  if (!zns_view_is_active(self)) return false;
  if (zn_view_is_absent(self->zn_view) || zns_home_is_faded(self)) return false;

  float d;
  if (zns_view_hit(self, origin, direction, &d, NULL, NULL) ==
      ZNS_VIEW_PART_NONE) {
    return false;
  }
  if (d >= *distance) return false;

  *distance = d;
  return true;
}

static bool
zns_view_is_dragging_content(struct zns_view *self)
{
  struct zn_ray_grab *grab = zn_server_get_singleton()->scene->ray->grab;
  return zns_default_ray_grab_get(grab) == NULL &&  // a press goes on
         self->press_part == ZNS_VIEW_PART_CONTENT;
}

/** During a drag and drop: the window under the ray is told what's over it
 * (wlroots' drag grab turns enter/motion into data-device events) */
static void
zns_view_drag_over(struct zns_view *self, enum zns_view_part part, double x,
    double y, uint32_t time_msec)
{
  struct zn_server *server = zn_server_get_singleton();
  struct wlr_seat *seat = server->input_manager->seat->wlr_seat;
  struct zn_view *view = self->zn_view;

  if (part != ZNS_VIEW_PART_CONTENT) {
    wlr_seat_pointer_notify_clear_focus(seat);
    return;
  }
  struct wlr_fbox fbox;
  zn_view_get_surface_fbox(view, &fbox);
  double view_sx = x - fbox.x, view_sy = y - fbox.y, sx, sy;
  struct wlr_surface *surface =
      view->impl->get_wlr_surface_at(view, view_sx, view_sy, &sx, &sy);
  if (!surface) {
    surface = view->surface;
    sx = view_sx;
    sy = view_sy;
  }
  wlr_seat_pointer_notify_enter(seat, surface, sx, sy);
  wlr_seat_pointer_notify_motion(seat, time_msec, sx, sy);
  wlr_seat_pointer_notify_frame(seat);
  // the pointer is there when it has been dropped, not where it began
  zn_cursor_move(server->scene->cursor, view->board, x, y);
}

/** Moves the hover between the app, the glass and the bar. */
static void
zns_view_update_hover(struct zns_view *self, vec3 origin, vec3 direction,
    uint32_t time_msec, bool entering)
{
  struct zn_server *server = zn_server_get_singleton();
  struct zn_cursor *cursor = server->scene->cursor;
  struct zn_view *view = self->zn_view;
  double x = 0, y = 0;

  if (view->board == NULL) return;

  enum zns_view_part part =
      zns_view_hit(self, origin, direction, NULL, &x, &y);

  // something is being dragged (from this app or another): it goes where
  // the ray points
  if (server->input_manager->seat->wlr_seat->drag) {
    zns_view_drag_over(self, part, x, y, time_msec);
    return;
  }

  // A drag that began in the app keeps going to the app, even past its edge.
  if (zns_view_is_dragging_content(self)) {
    if (zns_view_project(self, origin, direction, &(float){0}, &(float){0},
            &(float){0})) {
      cursor->grab->impl->motion_absolute(
          cursor->grab, view->board, x, y, time_msec);
    }
    return;
  }

  enum zns_view_part previous = entering ? ZNS_VIEW_PART_NONE
                                         : self->hover_part;
  self->hover_part = part;
  zns_overview_point(server->shell, self);

  zns_frame_update(self);

  if (part == ZNS_VIEW_PART_CONTENT) {
    zns_view_raise_if_hidden(self, x, y);
    if (previous != ZNS_VIEW_PART_CONTENT) {
      cursor->grab->impl->enter(cursor->grab, view->board, x, y);
    }
    cursor->grab->impl->motion_absolute(
        cursor->grab, view->board, x, y, time_msec);
  } else if (previous == ZNS_VIEW_PART_CONTENT) {
    // left the app for its glass or bar: the app drops its hover state
    cursor->grab->impl->leave(cursor->grab);
    wlr_seat_pointer_clear_focus(server->input_manager->seat->wlr_seat);
  }
}

static bool
zns_view_node_ray_motion(
    void *user_data, vec3 origin, vec3 direction, uint32_t time_msec)
{
  zns_view_update_hover(user_data, origin, direction, time_msec, false);
  return true;
}

static bool
zns_view_node_ray_enter(void *user_data, vec3 origin, vec3 direction)
{
  struct zns_view *self = user_data;
  zn_view_set_hovered(self->zn_view, true);
  zns_view_update_hover(user_data, origin, direction, 0, true);
  return true;
}

static bool
zns_view_node_ray_leave(void *user_data)
{
  struct zns_view *self = user_data;
  struct zn_server *server = zn_server_get_singleton();
  struct zn_cursor *cursor = server->scene->cursor;

  if (self->hover_part == ZNS_VIEW_PART_CONTENT) {
    cursor->grab->impl->leave(cursor->grab);

    // Let the app drop its hover state, unless a button is held (a drag).
    if (server->input_manager->seat->pressing_button_count == 0) {
      wlr_seat_pointer_clear_focus(server->input_manager->seat->wlr_seat);
    }
  }

  self->hover_part = ZNS_VIEW_PART_NONE;
  zn_view_set_hovered(self->zn_view, false);
  zns_frame_update(self);

  return true;
}

static bool
zns_view_node_ray_button(void *user_data, uint32_t time_msec, uint32_t button,
    enum wlr_button_state state)
{
  struct zns_view *self = user_data;
  struct zn_server *server = zn_server_get_singleton();
  struct zn_cursor *cursor = server->scene->cursor;
  bool first_press = state == WLR_BUTTON_PRESSED &&
                     server->input_manager->seat->pressing_button_count == 1;

  // a drag and drop carried here from another window (or this one): the
  // release is the drop, and wlroots' drag grab needs it wherever it lands
  if (server->input_manager->seat->wlr_seat->drag && !first_press) {
    cursor->grab->impl->button(cursor->grab, time_msec, button, state);
    return true;
  }

  // a picture in the overview is picked or carried off, or its window closed
  // by the button at its corner
  if (first_press) self->press_part = self->hover_part;
  bool picture = zns_overview_has(self);
  if (first_press && picture && self->press_part != ZNS_VIEW_PART_CLOSE) {
    self->press_part = ZNS_VIEW_PART_NONE;
    if (button == BTN_LEFT)
      zns_picture_ray_grab_start(server->scene->ray, zns_view_get_root(self));
    return true;
  }

  // its dialog has to be answered first: that one shows itself. Only the
  // move bar works meanwhile (it takes both along)
  struct zns_view *modal = first_press && !picture &&
                                   self->press_part != ZNS_VIEW_PART_BAR
                               ? zns_dialogs_get_modal(self)
                               : NULL;
  if (modal) {
    self->press_part = ZNS_VIEW_PART_NONE;
    zn_scene_set_focused_view(server->scene, modal->zn_view);
    zns_home_play_appear(modal);
    return true;
  }

  switch (self->press_part) {
    case ZNS_VIEW_PART_CONTENT:
      cursor->grab->impl->button(cursor->grab, time_msec, button, state);
      break;

    case ZNS_VIEW_PART_BAR:
      if (first_press && self->is_bar) {
        if (button == BTN_LEFT) {
          zns_bar_move_ray_grab_start(server->scene->ray);
        }
      } else if (first_press) {
        zns_frame_press_bar(self, button);
      }
      break;

    case ZNS_VIEW_PART_CLOSE:
    case ZNS_VIEW_PART_MINIMIZE:
    case ZNS_VIEW_PART_MAXIMIZE:
    case ZNS_VIEW_PART_ASK:
    case ZNS_VIEW_PART_LOCK:
    case ZNS_VIEW_PART_ABOVE:
      // on release over the button, like any button
      if (state == WLR_BUTTON_RELEASED && button == BTN_LEFT &&
          self->hover_part == self->press_part)
        zns_frame_press_button(self);
      break;

    case ZNS_VIEW_PART_RESIZE:
      if (first_press && button == BTN_LEFT && !self->zn_view->floating.locked) {
        zn_scene_set_focused_view(server->scene, self->zn_view);
        zns_view_resize_ray_grab_start(
            server->scene->ray, self, self->hover_edges);
      }
      break;

    case ZNS_VIEW_PART_PANEL:
      if (first_press) zn_scene_set_focused_view(server->scene, self->zn_view);
      break;

    case ZNS_VIEW_PART_NONE:
      break;
  }

  return true;
}

static bool
zns_view_node_ray_axis(void *user_data, uint32_t time_msec,
    enum wlr_axis_source source, enum wlr_axis_orientation orientation,
    double delta, int32_t delta_discrete)
{
  struct zns_view *self = user_data;
  struct zn_server *server = zn_server_get_singleton();
  struct zn_cursor *cursor = server->scene->cursor;

  if (self->hover_part != ZNS_VIEW_PART_CONTENT &&
      !zns_view_is_dragging_content(self)) {
    return true;
  }

  cursor->grab->impl->axis(
      cursor->grab, time_msec, source, orientation, delta, delta_discrete);

  return true;
}

static bool
zns_view_node_ray_frame(void *user_data)
{
  UNUSED(user_data);
  struct zn_server *server = zn_server_get_singleton();
  struct zn_cursor *cursor = server->scene->cursor;

  cursor->grab->impl->frame(cursor->grab);

  return true;
}

static const struct zns_node_interface node_implementation = {
    .ray_cast = zns_view_node_ray_cast,
    .ray_motion = zns_view_node_ray_motion,
    .ray_enter = zns_view_node_ray_enter,
    .ray_leave = zns_view_node_ray_leave,
    .ray_button = zns_view_node_ray_button,
    .ray_axis = zns_view_node_ray_axis,
    .ray_frame = zns_view_node_ray_frame,
};

unsigned long
zns_view_get_id(struct zns_view *self)
{
  return (unsigned long)((uintptr_t)self >> 4) & 0xffffffUL;
}

const char *
zns_view_get_app_id(struct zns_view *self)
{
  struct zn_view *view = self->zn_view;
  const char *app_id =
      view->impl->get_app_id ? view->impl->get_app_id(view) : NULL;
  return app_id ? app_id : "";
}

void
zns_view_set_locked(struct zns_view *self, bool locked)
{
  if (locked) zns_home_release_view(self);  // stop any glide where it is
  zn_view_set_locked(self->zn_view, locked);
}

static void
zns_view_handle_floating_move_request(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zns_view *self =
      zn_container_of(listener, self, floating_move_request_listener);
  struct zn_server *server = zn_server_get_singleton();

  // The app's title bar was pressed: the window now follows the ray until
  // the button is released. The 2D cursor stops tracking the press.
  if (self->zn_view->floating.locked) return;  // pinned: stays put
  zn_cursor_end_grab(server->scene->cursor);
  zns_view_move_ray_grab_start(server->scene->ray, self);
}

static void
zns_view_handle_fullscreen_request(struct wl_listener *listener, void *data)
{
  struct zns_view *self =
      zn_container_of(listener, self, fullscreen_request_listener);
  struct zn_server *server = zn_server_get_singleton();
  bool fullscreen = *(bool *)data;

  // fullscreen in VR is theatre (zns/home.h); Zen's own panels never go
  if (self->is_bar || self->is_launcher || zns_home_is_docked(self) || !server->shell ||
      server->display_system != ZN_DISPLAY_SYSTEM_IMMERSIVE) {
    if (self->zn_view->impl->set_fullscreen)
      self->zn_view->impl->set_fullscreen(self->zn_view, false);
    return;
  }
  zns_home_set_theatre(&server->shell->home, self, fullscreen);
  if (fullscreen) zn_scene_set_focused_view(server->scene, self->zn_view);
  zns_tiling_schedule(server->shell);
}

void
zns_view_get_corner(struct zns_view *self, vec3 corner)
{
  struct zn_view *view = self->zn_view;
  struct wlr_box area;
  view->impl->get_window_geom(view, &area);
  corner[0] = area.x / view->floating.pixel_per_meter -
              view->floating.size[0] / 2.f;
  corner[1] = view->floating.size[1] / 2.f -
              area.y / view->floating.pixel_per_meter;
  corner[2] = 0;
}

/** Before Zen notices the window's new size. It keeps the corner of the
 * surface where it is, shadow and all; here that becomes the window's own
 * corner, or the one opposite to the edges that are being dragged. */
static void
zns_view_handle_commit(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zns_view *self = zn_container_of(listener, self, commit_listener);
  struct zn_view *view = self->zn_view;
  struct wlr_box was = self->area;
  view->impl->get_window_geom(view, &self->area);
  if (!view->floating.placed || was.width == 0) return;
  if (was.width != self->area.width || was.height != self->area.height) {
    view->floating.pixel_per_meter /= self->shrunk;
    self->animation.ppm_from /= self->shrunk;
    self->animation.ppm_to /= self->shrunk;
    self->lift.pixel_per_meter /= self->shrunk;
    self->overview.pixel_per_meter /= self->shrunk;
    self->shrunk = 1;
  }
  vec3 shift = {was.x - self->area.x, self->area.y - was.y, 0};
  if (zn_server_now_msec() > self->growing_until) self->growing = 0;
  if (self->growing & WLR_EDGE_LEFT) shift[0] += was.width - self->area.width;
  if (self->growing & WLR_EDGE_TOP) shift[1] -= was.height - self->area.height;
  float ppm = view->floating.pixel_per_meter;
  if (self->lift.on) {  // in its own place it grows in the same way
    struct wlr_fbox fbox;
    zn_view_get_surface_fbox(view, &fbox);
    vec3 grown = {(fbox.width - view->floating.size[0] * ppm) / 2.f,
        (view->floating.size[1] * ppm - fbox.height) / 2.f, 0};
    glm_vec3_add(shift, grown, grown);
    glm_quat_rotatev(view->floating.rotation, grown, grown);
    glm_vec3_muladds(
        grown, 1.f / self->lift.pixel_per_meter, self->lift.center);
  }
  glm_quat_rotatev(view->floating.rotation, shift, shift);
  glm_vec3_muladds(shift, 1.f / ppm, view->floating.center);
}

static void
zns_view_handle_zn_view_destroy(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zns_view *self =
      zn_container_of(listener, self, zn_view_destroy_listener);

  zns_view_destroy(self);
}

int
zns_view_get_pid(struct zn_view *view)
{
  int pid = 0;
  uint32_t window;
  if (!zn_xwayland_view_get_x11(view, &pid, &window))
    wl_client_get_credentials(
        wl_resource_get_client(view->surface->resource), &pid, NULL, NULL);
  return pid;
}

struct zns_view *
zns_view_create(struct zn_view *zn_view)
{
  struct zns_view *self;
  struct zn_server *server = zn_server_get_singleton();

  self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    goto err;
  }

  self->zn_view = zn_view;
  self->shrunk = 1;
  self->node = zns_node_create(
      server->shell->root, self, &node_implementation, ZNS_NODE_VIEW);
  if (self->node == NULL) {
    zn_error("Failed to create zns_node");
    goto err_free;
  }

  wl_signal_init(&self->events.destroy);
  wl_list_insert(&server->shell->view_list, &self->link);

  zn_view->impl->get_window_geom(zn_view, &self->area);
  self->commit_listener.notify = zns_view_handle_commit;
  wl_list_insert(&zn_view->surface->events.commit.listener_list,
      &self->commit_listener.link);  // first of all

  self->zn_view_destroy_listener.notify = zns_view_handle_zn_view_destroy;
  wl_signal_add(&zn_view->events.destroy, &self->zn_view_destroy_listener);

  self->floating_move_request_listener.notify =
      zns_view_handle_floating_move_request;
  wl_signal_add(&zn_view->events.floating_move_request,
      &self->floating_move_request_listener);

  self->fullscreen_request_listener.notify = zns_view_handle_fullscreen_request;
  wl_signal_add(&zn_view->events.fullscreen_request,
      &self->fullscreen_request_listener);

  return self;

err_free:
  free(self);

err:
  return NULL;
}

void
zns_view_destroy(struct zns_view *self)
{
  struct zn_server *server = zn_server_get_singleton();

  // closed: where it was is where it reopens (the window list noted the spot
  // within the last 300 ms; its app id may already be gone here)
  zns_places_save(true);
  wl_signal_emit_mutable(&self->events.destroy, NULL);
  if (server->shell) zns_home_handle_view_destroy(&server->shell->home, self);
  if (server->shell) zns_lock_handle_view_destroy(server->shell, self);
  if (server->shell) {
    zns_arrows_forget(server->shell, self);
    zns_overview_forget(server->shell, self);
  }
  if (server->shell) zns_dialogs_forget(server->shell, self);
  if (server->shell) zns_desktop_forget(server->shell, self);
  if (server->shell) zns_desktop_schedule_focus_next(server->shell);

  wl_list_remove(&self->link);
  if (server->shell) zns_tiling_forget(server->shell, self);
  if (server->shell) zns_tiling_schedule(server->shell);
  wl_list_remove(&self->commit_listener.link);
  wl_list_remove(&self->zn_view_destroy_listener.link);
  wl_list_remove(&self->floating_move_request_listener.link);
  wl_list_remove(&self->fullscreen_request_listener.link);
  wl_list_remove(&self->events.destroy.listener_list);
  zns_node_destroy(self->node);
  free(self);
}
