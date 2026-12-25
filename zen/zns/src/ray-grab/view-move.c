#include "zns/ray-grab/view-move.h"

#include <cglm/quat.h>
#include <cglm/vec3.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <zen-common.h>

#include "zen/appearance/ray.h"
#include "zen/input/input-manager.h"
#include "zen/input/seat.h"
#include "zen/server.h"
#include "zns/frame.h"
#include "zns/home.h"
#include "zns/shell.h"
#include "zns/tiling.h"
#include "zns/view.h"

#define PULL_OUT_DISTANCE 0.15f  // meters carried before it leaves the grid
#define COME_OFF_DISTANCE 0.06f  // ... and the wall
#define CARRIED_DISTANCE 0.02f   // ... less: a click that wasn't steady
#define CLICK_MSEC 300           // ... if it was this short
#define PUT_BACK_MS 120
#define GROW_MSEC 200            // it was drawn smaller, to be in front
#define MIN_DISTANCE 0.3f        // meters
#define MAX_DISTANCE 6.0f        // meters
#define PUSH_PER_SCROLL 0.0012f  // meters per scrolled pixel

// The stick as a switch: pushed this many pixels lately. Fully over it sends
// 900 a second; a rest makes the next push a new one.
#define STICK_PUSH 50.f
#define STICK_LATELY_MSEC 120.f
#define STICK_REST_MSEC 60

static void zns_view_move_ray_grab_destroy(struct zns_view_move_ray_grab *self);

/** Where the grabbed point is now, from the window's middle, in its space. */
static void
zns_view_move_ray_grab_get_point(
    struct zns_view_move_ray_grab *self, vec3 point)
{
  struct zns_view *view = self->view;
  float ppm = view->zn_view->floating.pixel_per_meter;
  float radius = zn_view_get_curve_radius(view->zn_view);
  zns_view_get_corner(view, point);
  point[0] += (self->grab_share + 0.5f) * view->area.width / ppm;
  point[1] -= self->grab_y;
  if (self->from_bottom) point[1] -= view->area.height / ppm;
  if (radius > 0) {  // the window is bent
    float angle = point[0] / radius;
    point[0] = radius * sinf(angle);
    point[2] = radius * (1 - cosf(angle));
  }
}

/** Puts the window so that the grabbed point sits on the ray's tip. */
static void
zns_view_move_ray_grab_apply(struct zns_view_move_ray_grab *self)
{
  struct zn_shell *shell = zn_server_get_singleton()->shell;
  struct zn_ray *ray = self->base.ray;
  struct zn_view *view = self->view->zn_view;

  vec3 tip;
  glm_vec3_scale(ray->direction, self->distance, tip);
  glm_vec3_add(ray->origin, tip, tip);

  // Face the user: turn the window's front toward the ray's origin, upright.
  versor rotation;
  vec3 to_user;
  glm_vec3_sub(ray->origin, tip, to_user);
  to_user[1] = 0;
  if (glm_vec3_norm(to_user) > 1e-3f) {
    glm_quatv(rotation, atan2f(to_user[0], to_user[2]), (vec3){0, 1, 0});
  } else {
    glm_quat_copy(view->floating.rotation, rotation);
  }

  if (view->floating.locked) return;  // pinned while being carried: stop

  if (self->on_wall &&
      glm_vec3_distance(tip, self->start_tip) > COME_OFF_DISTANCE) {
    self->on_wall = false;
    zns_home_release_view(self->view);
    zns_desktop_pull_off(self->view);
  }
  if (!self->on_wall) {
    vec3 offset, center;
    if (self->start_lift.on) {
      float t = (float)(zn_server_now_msec() - self->start_msec) / GROW_MSEC;
      if (!shell->settings.animations) t = 1.f;
      view->floating.pixel_per_meter = glm_lerp(self->start_pixel_per_meter,
          self->start_lift.pixel_per_meter, fminf(t, 1.f));
    }
    zns_view_move_ray_grab_get_point(self, offset);
    glm_quat_rotatev(rotation, offset, offset);
    glm_vec3_sub(tip, offset, center);
    zn_view_set_floating_pose(
        view, center, rotation, view->floating.pixel_per_meter);
    zn_view_commit_appearance(view);
    zns_dialogs_follow(shell);
  }

  if (self->in_grid && !self->pulled_out &&
      glm_vec3_distance(view->floating.center, self->start_center) > PULL_OUT_DISTANCE) {
    self->pulled_out = true;
    zns_tiling_pull_out(shell, self->view);
  }

  // beside a window on the wall, a free part of it offers itself
  if (!self->chosen && !self->on_wall && zns_frame_can_maximize(self->view) &&
      glm_vec3_distance(tip, self->start_tip) > COME_OFF_DISTANCE) {
    enum zns_snap near = zns_snap_ghost_find_near(shell, self->view);
    if (near != self->refused) self->refused = ZNS_SNAP_NONE;
    zns_snap_ghost_show(shell, self->view,
        near == self->refused ? ZNS_SNAP_NONE : near);
  }

  zn_ray_set_length(ray, self->distance);
  zna_ray_commit(ray->appearance);
}

/** The outline goes to this part of the wall, or away. */
static void
zns_view_move_ray_grab_choose(
    struct zns_view_move_ray_grab *self, enum zns_snap where)
{
  struct zn_shell *shell = zn_server_get_singleton()->shell;
  if (!zns_frame_can_maximize(self->view)) return;
  self->chosen = where != ZNS_SNAP_NONE;
  if (!self->chosen)
    self->refused = zns_snap_ghost_find_near(shell, self->view);
  zns_snap_ghost_show(shell, self->view, where);
}

/** The stick went a step sideways or down (or back, up). */
static void
zns_view_move_ray_grab_step(
    struct zns_view_move_ray_grab *self, int x, int y)
{
  static const enum zns_snap parts[3][3] = {
      {ZNS_SNAP_TOP_LEFT, ZNS_SNAP_TOP, ZNS_SNAP_TOP_RIGHT},
      {ZNS_SNAP_LEFT, ZNS_SNAP_NONE, ZNS_SNAP_RIGHT},
      {ZNS_SNAP_BOTTOM_LEFT, ZNS_SNAP_BOTTOM, ZNS_SNAP_BOTTOM_RIGHT}};
  enum zns_snap now = zn_server_get_singleton()->shell->snap_ghost.where;
  int row = 1, column = 1;
  for (int i = 0; i < 9; i++) {
    if (parts[i / 3][i % 3] != now) continue;
    row = i / 3;
    column = i % 3;
  }
  row = glm_clamp(row + y, 0, 2);
  column = glm_clamp(column + x, 0, 2);
  zns_view_move_ray_grab_choose(self, parts[row][column]);
}

static void
zns_view_move_ray_grab_motion_relative(struct zn_ray_grab *grab_base,
    vec3 origin, float polar, float azimuthal, uint32_t time_msec)
{
  UNUSED(time_msec);
  struct zns_view_move_ray_grab *self = zn_container_of(grab_base, self, base);
  struct zn_ray *ray = self->base.ray;

  zns_ray_grab_move(ray, origin, polar, azimuthal);

  zns_view_move_ray_grab_apply(self);
}

static void
zns_view_move_ray_grab_button(struct zn_ray_grab *grab_base,
    uint32_t time_msec, uint32_t button, enum wlr_button_state state)
{
  UNUSED(time_msec);
  struct zns_view_move_ray_grab *self = zn_container_of(grab_base, self, base);
  struct zn_shell *shell = zn_server_get_singleton()->shell;
  struct zns_view *view = self->view;

  if (state == WLR_BUTTON_PRESSED && button != BTN_LEFT) {  // the stick
    zns_view_move_ray_grab_choose(self,
        shell->snap_ghost.where == ZNS_SNAP_MAXIMIZED ? ZNS_SNAP_NONE
                                                      : ZNS_SNAP_MAXIMIZED);
  }
  if (state != WLR_BUTTON_RELEASED || button != BTN_LEFT) return;

  bool snapped = shell->snap_ghost.where != ZNS_SNAP_NONE;
  if (snapped) {
    zns_desktop_snap(shell, view, shell->snap_ghost.where);
  } else if (self->in_grid && !self->pulled_out) {
    zns_tiling_schedule(shell);  // barely moved: it goes back to its tile
  } else if (!self->on_wall && !zns_home_is_assistant(view->zn_view) &&
             zn_server_now_msec() - self->start_msec < CLICK_MSEC &&
             glm_vec3_distance(view->zn_view->floating.center,
                 self->start_center) < CARRIED_DISTANCE) {
    // just a click: back, in front of the others if it was, or comes up now
    view->lift = self->start_lift;
    view->comes_up = true;
    if (view->lift.on)
      zns_home_animate_pose(&shell->home, view, self->start_center,
          view->snap.rotation, self->start_pixel_per_meter, PUT_BACK_MS);
    else
      zns_home_animate_corner(&shell->home, view, view->snap.corner,
          view->snap.rotation, PUT_BACK_MS);
  } else if (!self->on_wall && self->start_lift.on) {
    zns_home_animate_pose(&shell->home, view, view->zn_view->floating.center,
        view->zn_view->floating.rotation, self->start_lift.pixel_per_meter,
        PUT_BACK_MS);
  }
  zn_ray_end_grab(self->base.ray);
  if (snapped) zns_desktop_offer_rest(shell, view);
}

static void
zns_view_move_ray_grab_axis(struct zn_ray_grab *grab_base, uint32_t time_msec,
    enum wlr_axis_source source, enum wlr_axis_orientation orientation,
    double delta, int32_t delta_discrete)
{
  UNUSED(source);
  UNUSED(delta_discrete);
  struct zns_view_move_ray_grab *self = zn_container_of(grab_base, self, base);
  struct zn_shell *shell = zn_server_get_singleton()->shell;

  int axis = orientation == WLR_AXIS_ORIENTATION_VERTICAL ? 1 : 0;
  float *pushed = self->stick.pushed;
  uint32_t since = time_msec - self->stick.last_msec;
  self->stick.last_msec = time_msec;
  if (since > STICK_REST_MSEC) self->stick.done[0] = self->stick.done[1] = false;
  for (int i = 0; i < 2; i++) pushed[i] *= expf(-(since / STICK_LATELY_MSEC));
  pushed[axis] += delta;

  bool most = fabsf(pushed[axis]) > fabsf(pushed[!axis]);
  if (axis == 0 || shell->snap_ghost.where != ZNS_SNAP_NONE) {
    if (!most || fabsf(pushed[axis]) < STICK_PUSH || self->stick.done[axis])
      return;
    self->stick.done[axis] = true;
    if (axis == 1) self->stick.done[0] = true;  // the end of this push
    int step = pushed[axis] > 0 ? 1 : -1;
    zns_view_move_ray_grab_step(self, axis == 0 ? step : 0, axis ? step : 0);
    return;
  }
  if (!most || self->stick.done[0] || self->stick.done[1]) return;

  // Scrolling up (negative delta) pushes the window away.
  float distance = self->distance - delta * PUSH_PER_SCROLL;
  if (distance < MIN_DISTANCE) distance = MIN_DISTANCE;
  if (distance > MAX_DISTANCE) distance = MAX_DISTANCE;
  self->distance = distance;

  zns_view_move_ray_grab_apply(self);
}

static void
zns_view_move_ray_grab_frame(struct zn_ray_grab *grab_base)
{
  UNUSED(grab_base);
}

static void
zns_view_move_ray_grab_rebase(struct zn_ray_grab *grab_base)
{
  UNUSED(grab_base);
}

static void
zns_view_move_ray_grab_cancel(struct zn_ray_grab *grab_base)
{
  struct zns_view_move_ray_grab *self = zn_container_of(grab_base, self, base);
  zns_view_move_ray_grab_destroy(self);
}

static const struct zn_ray_grab_interface implementation = {
    .motion_relative = zns_view_move_ray_grab_motion_relative,
    .button = zns_view_move_ray_grab_button,
    .axis = zns_view_move_ray_grab_axis,
    .frame = zns_view_move_ray_grab_frame,
    .rebase = zns_view_move_ray_grab_rebase,
    .cancel = zns_view_move_ray_grab_cancel,
};

static void
zns_view_move_ray_grab_handle_view_destroy(
    struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zns_view_move_ray_grab *self =
      zn_container_of(listener, self, view_destroy_listener);

  if (self->base.ray->grab == &self->base) {
    zn_ray_end_grab(self->base.ray);
  }
}

static struct zns_view_move_ray_grab *
zns_view_move_ray_grab_create(struct zn_ray *ray, struct zns_view *view)
{
  struct zns_view_move_ray_grab *self;
  struct zn_view *zn_view = view->zn_view;

  self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    return NULL;
  }

  self->base.impl = &implementation;
  self->view = view;

  // The press put the ray's tip on the window: remember where, relative to
  // the window, so that point stays under the ray while carrying it.
  vec3 point, corner;
  zn_ray_get_tip(ray, self->start_tip);
  self->distance = fmaxf(ray->length, MIN_DISTANCE);
  self->start_msec = zn_server_now_msec();

  glm_vec3_sub(self->start_tip, zn_view->floating.center, point);
  versor inverse;
  glm_quat_inv(zn_view->floating.rotation, inverse);
  glm_quat_rotatev(inverse, point, point);
  float radius = zn_view_get_curve_radius(zn_view);
  if (radius > 0)
    point[0] = radius * asinf(glm_clamp(point[0] / radius, -1.f, 1.f));
  zns_view_get_corner(view, corner);
  float height = view->area.height / zn_view->floating.pixel_per_meter;
  self->grab_share = (point[0] - corner[0]) *
                         zn_view->floating.pixel_per_meter / view->area.width -
                     0.5f;
  self->grab_y = corner[1] - point[1];
  self->from_bottom = self->grab_y > height / 2.f;
  if (self->from_bottom) self->grab_y -= height;

  view->held = true;
  zns_home_orb_hold(view, true);  // Atrium: off the bar while carried

  struct zn_server *server = zn_server_get_singleton();
  glm_vec3_copy(zn_view->floating.center, self->start_center);
  self->start_lift = view->lift;
  self->start_pixel_per_meter = zn_view->floating.pixel_per_meter;
  self->in_grid = zns_tiling_has(server->shell, view);
  self->on_wall = view->snap.where != ZNS_SNAP_NONE;

  self->view_destroy_listener.notify =
      zns_view_move_ray_grab_handle_view_destroy;
  wl_signal_add(&view->events.destroy, &self->view_destroy_listener);

  return self;
}

static void
zns_view_move_ray_grab_destroy(struct zns_view_move_ray_grab *self)
{
  zns_snap_ghost_show(
      zn_server_get_singleton()->shell, self->view, ZNS_SNAP_NONE);
  zns_home_orb_hold(self->view, false);  // Atrium: back on the bar if near it
  self->view->held = false;
  if (glm_vec3_distance(self->view->zn_view->floating.center,
          self->start_center) > CARRIED_DISTANCE) {
    self->view->panel.moved = true;
    zns_dialogs_handle_moved(self->view);
  }
  zns_frame_update(self->view);
  wl_list_remove(&self->view_destroy_listener.link);
  free(self);
}

void
zns_view_move_ray_grab_start(struct zn_ray *ray, struct zns_view *view)
{
  struct zn_server *server = zn_server_get_singleton();

  if (!view->zn_view->floating.placed) return;

  // The app may ask to be moved after the button was already released.
  if (server->input_manager->seat->pressing_button_count == 0) return;

  struct zns_view_move_ray_grab *self =
      zns_view_move_ray_grab_create(ray, view);
  if (!self) return;

  zns_desktop_note_used(server->shell);
  zns_desktop_note_rest(server->shell, view);
  // it stays where the user puts it, even if Home had moved it back
  if (!self->on_wall) zns_home_release_view(view);

  zn_shell_ray_clear_focus(server->shell);
  zns_frame_update(view);
  zn_ray_start_grab(ray, &self->base);
}
