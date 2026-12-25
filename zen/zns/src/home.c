#include "zns/home.h"

#include <cglm/quat.h>
#include <cglm/vec3.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <time.h>
#include <zen-common.h>

#include "zen/server.h"
#include "zen/xr-input.h"
#include "zns/shell.h"
#include "zns/view.h"

// Where the launcher appears, relative to the user's eyes.
#define HOME_DISTANCE 0.85f  // meters in front
#define HOME_DROP 0.06f      // its center sits a little low
#define HOME_PIXEL_PER_METER 1300.f

// How far other windows move back while the launcher is open.
#define HOME_PUSH_DISTANCE 1.4f
// ... and the docked orbs while a bar menu (Agents) is open, how fast
#define MENU_PUSH_DISTANCE 0.45f
#define MENU_PUSH_SECONDS 0.22f

// The top bar: nearer than the windows (about 1.1 m), so its menus open in
// front of them, and curved around the user's eyes at that distance. Its
// pixel density scales with the distance, so it looks the size it did at
// 1.25 m with 780 px/m.
#define BAR_DISTANCE 0.72f  // meters from the user's eyes
#define BAR_PIXEL_PER_METER (780.f * 1.25f / BAR_DISTANCE)
#define BAR_DEGREES (GLM_PIf / 180.f)
#define BAR_ELEVATION_DEFAULT (-24.f * BAR_DEGREES)  // below eye level: a dock
#define BAR_ELEVATION_MIN (-55.f * BAR_DEGREES)
#define BAR_ELEVATION_MAX (40.f * BAR_DEGREES)
// It stays put while the user looks around it, and glides back in front of
// them once they face more than BAR_FOLLOW_START away, until it's within
// BAR_FOLLOW_STOP. Its half-width is about 35 degrees, so its ends can be
// looked at (eyes do part of the turning) without it moving.
#define BAR_FOLLOW_START (32.f * BAR_DEGREES)
#define BAR_FOLLOW_STOP (1.5f * BAR_DEGREES)
#define BAR_FOLLOW_SECONDS 0.3f  // time constant of that glide
#define BAR_ANCHOR_SECONDS 0.25f  // ... and of following the head's position
// "Auto-hide the Dock": it comes once the head is this near to its height (the
// eyes do the rest), and goes a moment after it is this far from it.
#define BAR_LOOK_START (11.f * BAR_DEGREES)
#define BAR_LOOK_STOP (16.f * BAR_DEGREES)
#define BAR_STAY_MSEC 800
#define BAR_FADE_SECONDS 0.2f
#define HOME_PUSH_DURATION_MS 380
#define HOME_RETURN_DURATION_MS 320

#define ANIMATION_FRAME_MS 11

static uint64_t
zns_home_now_msec(void)
{
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (uint64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

void
zns_home_get_viewer(vec3 head, vec3 forward)
{
  struct zn_server *server = zn_server_get_singleton();
  versor rotation;

  glm_vec3_copy((vec3){0, 0, -1}, forward);
  if (zn_xr_input_get_head_pose(server->xr_input, head, rotation)) {
    glm_quat_rotatev(rotation, forward, forward);
  } else {
    glm_vec3_copy((vec3){0, 0.8f, 0}, head);
  }

  forward[1] = 0;
  if (glm_vec3_norm(forward) < 0.1f) glm_vec3_copy((vec3){0, 0, -1}, forward);
  glm_vec3_normalize(forward);
}

void
zns_home_get_pose_around(vec3 eyes, float yaw, float elevation, float distance,
    vec3 center, versor rotation)
{
  center[0] = eyes[0] - distance * cosf(elevation) * sinf(yaw);
  center[1] = eyes[1] + distance * sinf(elevation);
  center[2] = eyes[2] - distance * cosf(elevation) * cosf(yaw);
  versor yaw_q, pitch_q;
  glm_quatv(yaw_q, yaw, (vec3){0, 1, 0});
  glm_quatv(pitch_q, elevation, (vec3){1, 0, 0});
  glm_quat_mul(yaw_q, pitch_q, rotation);
}

bool
zns_home_is_launcher(struct zn_view *view)
{
  const char *app_id = view->impl->get_app_id
                           ? view->impl->get_app_id(view)
                           : NULL;
  return app_id && strcmp(app_id, ZNS_HOME_APP_ID) == 0;
}

bool
zns_home_is_assistant(struct zn_view *view)
{
  const char *app_id = view->impl->get_app_id
                           ? view->impl->get_app_id(view)
                           : NULL;
  return app_id && (strcmp(app_id, ZNS_ASSISTANT_APP_ID) == 0 ||
                       strncmp(app_id, ZNS_AGENT_APP_ID_PREFIX,
                           strlen(ZNS_AGENT_APP_ID_PREFIX)) == 0);
}

/** Atrium itself (not another agent): the middle of the dock. */
static bool
zns_home_is_main_assistant(struct zn_view *view)
{
  const char *app_id = view->impl->get_app_id
                           ? view->impl->get_app_id(view)
                           : NULL;
  return app_id && strcmp(app_id, ZNS_ASSISTANT_APP_ID) == 0;
}

bool
zns_home_is_bar(struct zn_view *view)
{
  const char *app_id = view->impl->get_app_id
                           ? view->impl->get_app_id(view)
                           : NULL;
  return app_id && strcmp(app_id, ZNS_BAR_APP_ID) == 0;
}

static float
zns_home_wrap_angle(float angle)
{
  while (angle > GLM_PIf) angle -= 2 * GLM_PIf;
  while (angle < -GLM_PIf) angle += 2 * GLM_PIf;
  return angle;
}

static struct zns_view *
zns_home_find_bar(void)
{
  struct zn_server *server = zn_server_get_singleton();
  struct zns_view *view;
  if (server->shell == NULL) return NULL;
  wl_list_for_each (view, &server->shell->view_list, link) {
    if (view->is_bar && view->zn_view->floating.placed) return view;
  }
  return NULL;
}

/** Which way the user faces, seen from above; false when looking straight
 * up or down (no clear heading). */
static bool
zns_home_get_head_yaw(versor head_rotation, float *yaw)
{
  vec3 forward;
  glm_quat_rotatev(head_rotation, (vec3){0, 0, -1}, forward);
  if (sqrtf(forward[0] * forward[0] + forward[2] * forward[2]) < 0.35f) {
    return false;
  }
  *yaw = atan2f(-forward[0], -forward[2]);
  return true;
}

static const char *
zns_home_bar_state_path(void)
{
  static char path[4096];
  const char *state = getenv("XDG_STATE_HOME");
  const char *home = getenv("HOME");
  if (state && state[0]) {
    snprintf(path, sizeof path, "%s/zen/bar-elevation", state);
  } else {
    snprintf(path, sizeof path, "%s/.local/state/zen/bar-elevation",
        home ? home : "/tmp");
  }
  return path;
}

static float
zns_home_clamp_elevation(float elevation)
{
  if (!(elevation >= BAR_ELEVATION_MIN)) return BAR_ELEVATION_MIN;  // NaN too
  if (elevation > BAR_ELEVATION_MAX) return BAR_ELEVATION_MAX;
  return elevation;
}

#define TRAY_DISTANCE (BAR_DISTANCE - 0.02f)  // the Apps tray, on the bar
#define TRAY_GAP 0.022f  // meters between the tray and the bar
#define ORB_GAP 0.028f    // meters between its controls and the bar
#define ORB_SNAP 0.18f    // dropped this near its spot: it docks again

#define DOCK_GAP 0.02f    // meters between agents' orbs on the bar

/** An agent panel's size in meters (before it is placed: from its surface). */
static void
zns_home_view_size(struct zn_view *view, float *width, float *height)
{
  *width = view->geometry.size[0];
  *height = view->geometry.size[1];
  if (!(*width > 0 && *height > 0 && isfinite(*width) && isfinite(*height))) {
    struct wlr_fbox fbox;
    zn_view_get_surface_fbox(view, &fbox);
    float ppm = view->floating.pixel_per_meter > 0 ? view->floating.pixel_per_meter
                                                   : BAR_PIXEL_PER_METER;
    *width = fbox.width / ppm;
    *height = fbox.height / ppm;
  }
}

static bool
zns_home_in_dock(struct zns_view *view)
{
  return zns_home_is_assistant(view->zn_view) && !view->dock.undocked &&
         !view->dock.held;
}

void
zns_home_dock_new_agent(struct zns_home *self, struct zns_view *view)
{
  struct zn_server *server = zn_server_get_singleton();
  view->dock.undocked = false;  // every agent starts on the bar
  view->dock.held = false;
  if (zns_home_is_main_assistant(view->zn_view)) {
    view->dock.side = 0;
    view->dock.order = 0;
    return;
  }
  // the side with fewer agents: right first, then left, right...
  int right = 0, left = 0;
  struct zns_view *other;
  wl_list_for_each (other, &server->shell->view_list, link) {
    if (other == view || !zns_home_is_assistant(other->zn_view)) continue;
    if (other->dock.side > 0) right++;
    if (other->dock.side < 0) left++;
  }
  view->dock.side = right <= left ? 1 : -1;
  view->dock.order = ++self->bar.dock_orders;
}

/** How far along the bar (meters, + to the right) an agent's orb sits from
 * the middle: Atrium in the middle, the others outward on their side in the
 * order they opened, each as wide as it is (an opened chat pushes the ones
 * further out along). */
static float
zns_home_dock_offset(struct zns_view *orb)
{
  if (orb->dock.side == 0) return 0;
  struct zn_server *server = zn_server_get_singleton();
  float width, height, reach = 0;
  struct zns_view *other;
  wl_list_for_each (other, &server->shell->view_list, link) {
    if (!zns_home_in_dock(other)) continue;
    if (other->dock.side == 0) {  // Atrium, in the middle
      zns_home_view_size(other->zn_view, &width, &height);
      reach += width / 2.f + DOCK_GAP;
    } else if (other != orb && other->dock.side == orb->dock.side &&
               other->dock.order < orb->dock.order) {  // nearer the middle
      zns_home_view_size(other->zn_view, &width, &height);
      reach += width + DOCK_GAP;
    }
  }
  if (reach == 0) reach = DOCK_GAP / 2.f;  // no Atrium on the bar
  zns_home_view_size(orb->zn_view, &width, &height);
  return orb->dock.side * (reach + width / 2.f);
}

/** How far the orbs ride from the eyes: on the bar's sphere, or further
 * back while a bar menu has the stage. */
static float
zns_home_orb_radius(struct zns_home *self)
{
  float t = self->bar.menu_push;
  return BAR_DISTANCE + MENU_PUSH_DISTANCE * t * t * (3.f - 2.f * t);
}

/** Where Atrium's window rides: centred just above the middle of the bar
 * (clear of it), on the bar's sphere, facing the eyes. It grows upward
 * from there when it opens up. */
static void
zns_home_orb_pose(struct zns_home *self, struct zns_view *bar,
    struct zns_view *orb, vec3 center, versor rotation)
{
  struct zn_view *view = orb->zn_view;
  float radius = zns_home_orb_radius(self);
  float width, height;
  zns_home_view_size(view, &width, &height);

  // its glass and controls, around the picture (meters, y down)
  struct zn_view_floating_layout layout;
  zn_view_get_floating_layout(view, &layout);
  float bottom = fmaxf(fmaxf(layout.panel[3], layout.bar[3]),
      fmaxf(layout.close[3], layout.lock[3]));
  if (!(bottom >= height)) bottom = height;  // no layout yet

  float bar_height = bar->zn_view->geometry.size[1];
  // the open Apps tray sits on the bar too: the orb rides on top of it
  float tray_height = 0;
  if (self->view && self->bar.elevation < 0) {
    struct wlr_fbox fbox;
    zn_view_get_surface_fbox(self->view->zn_view, &fbox);
    float h = fbox.height / HOME_PIXEL_PER_METER;
    if (h > 0 && isfinite(h)) tray_height = TRAY_GAP + h;
  }
  float elevation = self->bar.elevation +
                    (bar_height / 2.f + tray_height + ORB_GAP +
                        (bottom - height) + height / 2.f) /
                        radius;
  // over the bar's middle (Atrium) or beside it (the other agents)
  float yaw = self->bar.yaw -
              zns_home_dock_offset(orb) / (radius * fmaxf(cosf(elevation), 0.2f));

  zns_home_get_pose_around(
      self->bar.anchor, yaw, elevation, radius, center, rotation);
}

static bool
zns_home_apply_one_orb(
    struct zns_home *self, struct zns_view *bar, struct zns_view *orb)
{
  struct zn_view *view = orb->zn_view;
  // just mapped, never placed: no scale yet, so give it the bar's
  float ppm = view->floating.pixel_per_meter;
  if (!(ppm > 0) || !isfinite(ppm)) ppm = BAR_PIXEL_PER_METER;
  vec3 center;
  versor rotation;
  zns_home_orb_pose(self, bar, orb, center, rotation);
  view->floating.bend_radius = zns_home_orb_radius(self);  // its sphere
  if (glm_vec3_distance(center, view->floating.center) < 0.0005f &&
      1.f - fabsf(glm_quat_dot(rotation, view->floating.rotation)) < 1e-7f) {
    return false;
  }
  zns_home_release_view(orb);  // no glide of its own: it rides
  zn_view_set_floating_pose(view, center, rotation, ppm);
  zn_view_commit_appearance(view);
  return true;
}

static float
zns_home_pitch(vec3 direction)
{
  float y = direction[1] / glm_vec3_norm(direction);
  return asinf(y > 1.f ? 1.f : y < -1.f ? -1.f : y);
}

/** The bar, or an orb that rides on it, is as much there as the bar is; an
 * orb is away while the overview is open, too. */
static void
zns_home_fade(struct zns_home *self, struct zns_view *view)
{
  bool docked = zns_home_in_dock(view);
  float shown = view->is_bar || docked ? self->bar.shown : 1.f;
  if (docked) shown = fminf(shown, self->bar.orbs_shown);
  view->zn_view->floating.appear = shown;
  view->zn_view->floating.hidden = shown == 0.f;
  view->zn_view->appearance_damage |= ZNA_VIEW_DAMAGE_GEOMETRY;
  zn_view_commit_appearance(view->zn_view);
}

/** Places every docked agent's orb on the bar. */
static bool
zns_home_apply_orb(struct zns_home *self, struct zns_view *bar)
{
  struct zn_server *server = zn_server_get_singleton();
  bool moved = false;
  struct zns_view *orb;
  wl_list_for_each (orb, &server->shell->view_list, link) {
    bool docked = zns_home_in_dock(orb);
    if (orb->zn_view->floating.docked != docked) {  // resize handle off/on
      orb->zn_view->floating.docked = docked;
      if (fminf(self->bar.shown, self->bar.orbs_shown) < 1.f)
        zns_home_fade(self, orb);
      zn_view_commit_appearance(orb->zn_view);
      moved = true;
    }
    if (docked && zns_home_apply_one_orb(self, bar, orb)) moved = true;
  }
  return moved;
}

bool
zns_home_is_docked(struct zns_view *view)
{
  return zns_home_in_dock(view) && zns_home_find_bar() != NULL;
}

bool
zns_home_is_faded(struct zns_view *view)
{
  struct zn_server *server = zn_server_get_singleton();
  if (server->shell == NULL) return false;
  const struct zns_home *self = &server->shell->home;
  bool docked = zns_home_in_dock(view);
  return (self->bar.shown == 0.f && (view->is_bar || docked)) ||
         (self->bar.orbs_shown == 0.f && docked);
}

static void
zns_home_set_bar_shown(struct zns_home *self, float shown)
{
  if (self->bar.shown == shown) return;
  self->bar.shown = shown;
  struct zns_view *view;
  wl_list_for_each (
      view, &zn_server_get_singleton()->shell->view_list, link) {
    if (view->is_bar || zns_home_in_dock(view)) zns_home_fade(self, view);
  }
  zns_ray_grab_refresh();
}

static void
zns_home_set_orbs_shown(struct zns_home *self, float shown)
{
  if (self->bar.orbs_shown == shown) return;
  self->bar.orbs_shown = shown;
  struct zns_view *view;
  wl_list_for_each (
      view, &zn_server_get_singleton()->shell->view_list, link) {
    if (zns_home_in_dock(view)) zns_home_fade(self, view);
  }
  zns_ray_grab_refresh();
}

void
zns_home_show_bar(struct zns_home *self)
{
  zns_home_set_bar_shown(self, 1.f);
}

void
zns_home_orb_hold(struct zns_view *view, bool held)
{
  struct zn_server *server = zn_server_get_singleton();
  if (server->shell == NULL || !zns_home_is_assistant(view->zn_view)) return;
  struct zns_home *self = &server->shell->home;
  struct zns_view *bar = zns_home_find_bar();

  if (held) {
    view->dock.held = true;
    view->zn_view->floating.bend_radius = 0;  // an ordinary window again
    zn_view_commit_appearance(view->zn_view);
    return;
  }
  if (!view->dock.held) return;
  view->dock.held = false;
  if (bar == NULL) {
    view->dock.undocked = true;
    return;
  }
  vec3 spot;
  versor rotation;
  view->dock.undocked = false;  // where it would sit, counting itself in
  zns_home_orb_pose(self, bar, view, spot, rotation);
  view->dock.undocked =
      glm_vec3_distance(spot, view->zn_view->floating.center) >= ORB_SNAP;
  if (!view->dock.undocked) {
    zns_home_apply_orb(self, bar);
  } else {
    view->zn_view->floating.bend_radius = 0;
    zn_view_commit_appearance(view->zn_view);
  }
}

/** Poses the bar from zns_home::bar (skips changes too small to see). */

/** Where the Apps tray rides: on the bar's sphere (a touch nearer), right
 * above the bar's middle while the bar is low, under it while it's high. */
static bool
zns_home_tray_pose(struct zns_home *self, struct zns_view *bar,
    struct zns_view *tray, vec3 center, versor rotation)
{
  if (!self->bar.has_anchor || !bar->zn_view->floating.placed) return false;
  struct wlr_fbox fbox;
  zn_view_get_surface_fbox(tray->zn_view, &fbox);
  float height = fbox.height / HOME_PIXEL_PER_METER;
  if (!(height > 0) || !isfinite(height)) return false;

  float radius = TRAY_DISTANCE;
  float bar_half = bar->zn_view->geometry.size[1] / 2.f / BAR_DISTANCE;
  if (!isfinite(bar_half)) bar_half = 0.028f;
  float reach = bar_half + (TRAY_GAP + height / 2.f) / radius;
  float yaw = self->bar.yaw;
  float elevation = self->bar.elevation < 0 ? self->bar.elevation + reach
                                             : self->bar.elevation - reach;

  zns_home_get_pose_around(
      self->bar.anchor, yaw, elevation, radius, center, rotation);
  return true;
}

/** The open Apps tray goes with the bar. */
static bool
zns_home_apply_tray(struct zns_home *self, struct zns_view *bar)
{
  struct zns_view *tray = self->view;
  if (tray == NULL) return false;
  vec3 center;
  versor rotation;
  if (!zns_home_tray_pose(self, bar, tray, center, rotation)) return false;
  struct zn_view *view = tray->zn_view;
  view->floating.chromeless = true;
  view->floating.bend_radius = TRAY_DISTANCE;  // curved like the bar
  if (view->floating.placed &&
      glm_vec3_distance(center, view->floating.center) < 0.0005f &&
      1.f - fabsf(glm_quat_dot(rotation, view->floating.rotation)) < 1e-7f) {
    return false;
  }
  zns_home_release_view(tray);
  zn_view_set_floating_pose(view, center, rotation, HOME_PIXEL_PER_METER);
  zn_view_commit_appearance(view);
  return true;
}

static bool
zns_home_apply_bar(struct zns_home *self, struct zns_view *bar)
{
  vec3 center;
  versor rotation;
  zns_home_get_pose_around(self->bar.anchor, self->bar.yaw,
      self->bar.elevation, BAR_DISTANCE, center, rotation);

  struct zn_view *view = bar->zn_view;
  view->floating.chromeless = true;
  view->floating.bend_radius = BAR_DISTANCE;  // every part as far from them
  bool moved = false;
  if (!(view->floating.placed &&
          glm_vec3_distance(center, view->floating.center) < 0.0005f &&
          1.f - fabsf(glm_quat_dot(rotation, view->floating.rotation)) <
              1e-7f)) {
    zn_view_set_floating_pose(view, center, rotation, BAR_PIXEL_PER_METER);
    zn_view_commit_appearance(view);
    moved = true;
  }
  if (zns_home_apply_orb(self, bar)) moved = true;
  if (zns_home_apply_tray(self, bar)) moved = true;
  return moved;
}

void
zns_home_place_bar(struct zns_view *bar)
{
  struct zn_server *server = zn_server_get_singleton();
  struct zns_home *self = &server->shell->home;
  vec3 head;
  versor head_rotation;

  if (zn_xr_input_get_head_pose(server->xr_input, head, head_rotation)) {
    float yaw;
    if (zns_home_get_head_yaw(head_rotation, &yaw)) self->bar.yaw = yaw;
  } else {
    glm_vec3_copy((vec3){0, 0.8f, 0}, head);
  }
  glm_vec3_copy(head, self->bar.anchor);
  self->bar.has_anchor = true;
  self->bar.following = false;
  zns_home_show_bar(self);
  zns_home_apply_bar(self, bar);
}

void
zns_home_follow_head(struct zns_home *self)
{
  struct zn_server *server = zn_server_get_singleton();
  struct zns_view *bar = zns_home_find_bar();
  vec3 head;
  versor head_rotation;
  if (bar == NULL) return;
  if (!zn_xr_input_get_head_pose(server->xr_input, head, head_rotation)) {
    return;
  }

  uint64_t now = zns_home_now_msec();
  float dt = self->bar.last_msec ? (now - self->bar.last_msec) / 1000.f : 0.f;
  if (dt > 0.1f) dt = 0.1f;  // after a pause: no leap
  self->bar.last_msec = now;

  // follow where the head is, softly; jump if it moved far (recentered)
  if (!self->bar.has_anchor ||
      glm_vec3_distance(head, self->bar.anchor) > 1.f) {
    glm_vec3_copy(head, self->bar.anchor);
    self->bar.has_anchor = true;
  } else {
    float k = 1.f - expf(-dt / BAR_ANCHOR_SECONDS);
    glm_vec3_lerp(self->bar.anchor, head, k, self->bar.anchor);
  }

  // ... and, lazily, where it faces
  float head_yaw;
  if (zns_home_get_head_yaw(head_rotation, &head_yaw)) {
    float away = zns_home_wrap_angle(head_yaw - self->bar.yaw);
    bool pointed_at = server->shell->ray_focus == bar->node;
    if (!self->bar.following && !self->bar.dragging && !pointed_at &&
        fabsf(away) > BAR_FOLLOW_START) {
      self->bar.following = true;
    }
    if (self->bar.following) {
      float k = 1.f - expf(-dt / BAR_FOLLOW_SECONDS);
      self->bar.yaw = zns_home_wrap_angle(self->bar.yaw + away * k);
      if (fabsf(zns_home_wrap_angle(head_yaw - self->bar.yaw)) <
          BAR_FOLLOW_STOP) {
        self->bar.following = false;
      }
    }
  }

  // there, or not: see BAR_LOOK_START. In theatre only when you look at it
  vec3 looks = {0, 0, -1};
  glm_quat_rotatev(head_rotation, looks, looks);
  if ((server->shell->settings.dock_fixed && self->theatre == NULL) ||
      fabsf(zns_home_pitch(looks) - self->bar.elevation) <
          (self->bar.shown > 0 ? BAR_LOOK_STOP : BAR_LOOK_START) ||
      server->shell->ray_focus == bar->node ||
      server->scene->focused_view == bar->zn_view || self->bar.dragging ||
      self->bar.menu_open || self->view) {
    self->bar.wanted_msec = now;
  }
  float fade = server->shell->settings.animations ? dt / BAR_FADE_SECONDS : 1;
  zns_home_set_bar_shown(self,
      now - self->bar.wanted_msec < BAR_STAY_MSEC
          ? fminf(1.f, self->bar.shown + fade)
          : fmaxf(0.f, self->bar.shown - fade));

  // the overview has its windows where the orbs are: they fade out for it
  zns_home_set_orbs_shown(self,
      zns_overview_is_open(server->shell)
          ? fmaxf(0.f, self->bar.orbs_shown - fade)
          : fminf(1.f, self->bar.orbs_shown + fade));

  // the orbs step back while a bar menu is open, and return after
  float goal = self->bar.menu_open ? 1.f : 0.f;
  if (self->bar.menu_push != goal) {
    float step = dt / MENU_PUSH_SECONDS;
    self->bar.menu_push = goal > self->bar.menu_push
                              ? fminf(goal, self->bar.menu_push + step)
                              : fmaxf(goal, self->bar.menu_push - step);
  }

  if (zns_home_apply_bar(self, bar)) zns_ray_grab_refresh();
}

static void
zns_home_save_bar_elevation(struct zns_home *self)
{
  FILE *file = fopen(zns_home_bar_state_path(), "w");
  if (file == NULL) return;
  fprintf(file, "%.2f\n", self->bar.elevation / BAR_DEGREES);
  fclose(file);
}

void
zns_home_bar_set_elevation(struct zns_home *self, float elevation)
{
  self->bar.elevation = zns_home_clamp_elevation(elevation);
  zns_home_save_bar_elevation(self);
  struct zns_view *bar = zns_home_find_bar();
  if (bar) zns_home_apply_bar(self, bar);
}

float
zns_home_bar_get_elevation(struct zns_home *self)
{
  return self->bar.elevation;
}

bool
zns_home_bar_grab(struct zns_home *self, vec3 origin, vec3 direction)
{
  struct zns_view *bar = zns_home_find_bar();
  float distance;
  if (bar == NULL || zns_home_is_faded(bar) ||
      !zns_view_is_hit(bar, origin, direction, &distance))
    return false;
  zns_home_bar_drag_begin(self, direction);
  return true;
}

void
zns_home_bar_drag_begin(struct zns_home *self, vec3 direction)
{
  self->bar.dragging = true;
  self->bar.following = false;
  self->bar.drag_pitch = zns_home_pitch(direction);
  self->bar.drag_elevation = self->bar.elevation;
}

void
zns_home_bar_drag(struct zns_home *self, vec3 direction)
{
  if (!self->bar.dragging) return;
  // the bar's height follows the controller's tilt, one to one
  self->bar.elevation = zns_home_clamp_elevation(self->bar.drag_elevation +
                                                 zns_home_pitch(direction) -
                                                 self->bar.drag_pitch);
  struct zns_view *bar = zns_home_find_bar();
  if (bar) zns_home_apply_bar(self, bar);
}

void
zns_home_bar_release(struct zns_home *self)
{
  if (!self->bar.dragging) return;
  self->bar.dragging = false;
  zns_home_save_bar_elevation(self);
}

static int
zns_home_handle_animation_timer(void *data)
{
  struct zns_home *self = data;
  struct zn_server *server = zn_server_get_singleton();
  uint64_t now = zns_home_now_msec();
  bool running = false, moved = false;

  struct zns_view *view;
  wl_list_for_each (view, &server->shell->view_list, link) {
    if (!view->animation.active) continue;
    moved = true;

    float t = view->animation.duration_ms > 0
                  ? (float)(now - view->animation.start_msec) /
                        view->animation.duration_ms
                  : 1.f;
    if (t >= 1.f) {
      t = 1.f;
      view->animation.active = false;
    } else {
      running = true;
    }
    float eased = 1.f - powf(1.f - t, 3.f);  // ease out: fast, then settle

    vec3 center;
    glm_vec3_lerp(view->animation.from, view->animation.to, eased, center);

    struct zn_view *zn_view = view->zn_view;
    versor rotation;
    glm_quat_copy(zn_view->floating.rotation, rotation);
    float ppm = zn_view->floating.pixel_per_meter;
    if (view->animation.pose) {  // turns and scales on its way
      glm_quat_slerp(view->animation.turn_from, view->animation.turn_to, eased,
          rotation);
      ppm = view->animation.ppm_from +
            (view->animation.ppm_to - view->animation.ppm_from) * eased;
    } else if (view->animation.corner) {  // center from the corner, at today's size
      glm_quat_slerp(view->animation.turn_from, view->animation.turn_to, eased,
          rotation);
      vec3 corner;
      zns_view_get_corner(view, corner);
      glm_quat_rotatev(rotation, corner, corner);
      glm_vec3_sub(center, corner, center);
    }
    zn_view_set_floating_pose(zn_view, center, rotation, ppm);
    zn_view_commit_appearance(zn_view);
  }

  if (running) {
    wl_event_source_timer_update(self->animation_timer, ANIMATION_FRAME_MS);
  }
  if (moved) {
    zns_dialogs_follow(server->shell);
    zns_ray_grab_refresh();
  }

  return 0;
}

static void
zns_home_start_glide(
    struct zns_home *self, struct zns_view *view, uint32_t duration_ms)
{
  struct zn_shell *shell = zn_server_get_singleton()->shell;
  view->animation.start_msec = zns_home_now_msec();
  view->animation.duration_ms = shell->settings.animations ? duration_ms : 0;
  view->animation.active = true;
  wl_event_source_timer_update(self->animation_timer, 1);
}

void
zns_home_animate(struct zns_home *self, struct zns_view *view, vec3 to,
    uint32_t duration_ms)
{
  if (!view->zn_view->floating.placed) return;

  if (view->animation.active && view->animation.pose) {
    // it is growing or shrinking: that goes on
    zns_home_animate_pose(self, view, to, view->animation.turn_to,
        view->animation.ppm_to, duration_ms);
    return;
  }
  glm_vec3_copy(view->zn_view->floating.center, view->animation.from);
  glm_vec3_copy(to, view->animation.to);
  view->animation.corner = false;
  view->animation.pose = false;
  zns_home_start_glide(self, view, duration_ms);
}

void
zns_home_animate_corner(struct zns_home *self, struct zns_view *view,
    vec3 corner, versor rotation, uint32_t duration_ms)
{
  struct zn_view *zn_view = view->zn_view;
  if (!zn_view->floating.placed) return;

  zns_view_get_corner(view, view->animation.from);
  glm_quat_rotatev(zn_view->floating.rotation, view->animation.from,
      view->animation.from);
  glm_vec3_add(zn_view->floating.center, view->animation.from,
      view->animation.from);
  glm_vec3_copy(corner, view->animation.to);
  glm_quat_copy(zn_view->floating.rotation, view->animation.turn_from);
  glm_quat_copy(rotation, view->animation.turn_to);
  view->animation.corner = true;
  view->animation.pose = false;
  zns_home_start_glide(self, view, duration_ms);
}

void
zns_home_animate_pose(struct zns_home *self, struct zns_view *view,
    vec3 center, versor rotation, float pixel_per_meter, uint32_t duration_ms)
{
  struct zn_view *zn_view = view->zn_view;
  if (!zn_view->floating.placed) return;

  glm_vec3_copy(zn_view->floating.center, view->animation.from);
  glm_vec3_copy(center, view->animation.to);
  glm_quat_copy(zn_view->floating.rotation, view->animation.turn_from);
  glm_quat_copy(rotation, view->animation.turn_to);
  view->animation.ppm_from = zn_view->floating.pixel_per_meter;
  view->animation.ppm_to = pixel_per_meter;
  view->animation.corner = false;
  view->animation.pose = true;
  zns_home_start_glide(self, view, duration_ms);
}

void
zns_home_play_appear(struct zns_view *view)
{
  if (zn_server_get_singleton()->shell->settings.animations)
    zn_view_play_appear(view->zn_view);
}

void
zns_home_release_view(struct zns_view *view)
{
  view->animation.active = false;
  view->pushed = false;
  view->lift.on = false;
  view->comes_up = false;
}

void
zns_home_get_goal(struct zns_view *view, vec3 center, versor rotation,
    float *pixel_per_meter)
{
  struct zn_view *zn_view = view->zn_view;
  glm_vec3_copy(zn_view->floating.center, center);
  glm_quat_copy(zn_view->floating.rotation, rotation);
  *pixel_per_meter = zn_view->floating.pixel_per_meter;
  if (!view->animation.active) return;

  glm_vec3_copy(view->animation.to, center);
  if (view->animation.pose || view->animation.corner)
    glm_quat_copy(view->animation.turn_to, rotation);
  if (view->animation.pose) *pixel_per_meter = view->animation.ppm_to;
  if (view->animation.corner) {
    vec3 corner;  // to there from the center
    zns_view_get_corner(view, corner);
    glm_quat_rotatev(rotation, corner, corner);
    glm_vec3_sub(center, corner, center);
  }
}

void
zns_home_get_rest(struct zns_view *view, vec3 center, versor rotation,
    float *pixel_per_meter)
{
  if (view->overview.in) {
    glm_vec3_copy(view->overview.center, center);
    glm_quat_copy(view->overview.rotation, rotation);
    *pixel_per_meter = view->overview.pixel_per_meter;
    return;
  }
  zns_home_get_goal(view, center, rotation, pixel_per_meter);
  if (view->pushed) glm_vec3_copy(view->rest_center, center);
  if (view->lift.on) {
    glm_vec3_copy(view->lift.center, center);
    *pixel_per_meter = view->lift.pixel_per_meter;
  }
}

/** Every window but `except` (and the bar, the docked orbs, locked windows,
 * one in theatre, and those that go along with you or with a window) steps
 * back, away from the user, remembering where it was. */
static void
zns_home_push_back(struct zns_home *self, struct zns_view *except)
{
  struct zn_server *server = zn_server_get_singleton();
  vec3 head, forward;
  zns_overview_close(server->shell, NULL);
  zns_home_get_viewer(head, forward);
  struct zns_view *view;
  wl_list_for_each (view, &server->shell->view_list, link) {
    if (view == except || view == self->theatre || view->is_bar ||
        zns_home_is_docked(view) ||
        !view->zn_view->floating.placed ||
        view->zn_view->floating.locked || zns_view_goes_with_you(view) ||
        zns_view_get_parent(view))
      continue;

    if (!view->pushed) {
      view->pushed = true;
      // if it was already gliding somewhere, that is where it belongs
      if (view->animation.active) {
        glm_vec3_copy(view->animation.to, view->rest_center);
      } else {
        glm_vec3_copy(view->zn_view->floating.center, view->rest_center);
      }
    }

    vec3 away, target;
    glm_vec3_sub(view->rest_center, head, away);
    if (glm_vec3_norm(away) < 0.05f) glm_vec3_copy(forward, away);
    glm_vec3_normalize(away);
    glm_vec3_scale(away, HOME_PUSH_DISTANCE, away);
    glm_vec3_add(view->rest_center, away, target);

    zns_home_animate(self, view, target, HOME_PUSH_DURATION_MS);
  }
}

/** The pushed windows come back where they were. */
static void
zns_home_bring_back(struct zns_home *self, struct zns_view *except)
{
  struct zn_server *server = zn_server_get_singleton();
  struct zns_view *other;
  wl_list_for_each (other, &server->shell->view_list, link) {
    if (other == except || !other->pushed) continue;
    other->pushed = false;
    zns_home_animate(self, other, other->rest_center, HOME_RETURN_DURATION_MS);
  }
}

void
zns_home_restage(struct zns_home *self, struct zns_view *except)
{
  if (self->view || self->theatre || self->bar.menu_open)
    zns_home_push_back(self, except);
}

void
zns_home_set_menu(struct zns_home *self, bool open)
{
  if (self->bar.menu_open == open) return;
  self->bar.menu_open = open;
  if (open) {
    zns_home_push_back(self, NULL);
  } else if (self->view == NULL && self->theatre == NULL) {
    // (the Apps tray and a theatre keep them back)
    zns_home_bring_back(self, NULL);
  }
}

void
zns_home_place(struct zns_home *self, struct zns_view *launcher)
{
  vec3 head, forward;
  zns_home_get_viewer(head, forward);

  vec3 center;
  glm_vec3_scale(forward, HOME_DISTANCE, center);
  glm_vec3_add(head, center, center);
  center[1] -= HOME_DROP;

  versor rotation;
  glm_quatv(rotation, atan2f(-forward[0], -forward[2]), (vec3){0, 1, 0});

  // attached to the bar (a tray right above it) when there is one
  struct zns_view *bar = zns_home_find_bar();
  if (bar) {
    zns_home_tray_pose(self, bar, launcher, center, rotation);
    launcher->zn_view->floating.bend_radius = TRAY_DISTANCE;
  }

  launcher->zn_view->floating.chromeless = true;
  zn_view_set_floating_pose(
      launcher->zn_view, center, rotation, HOME_PIXEL_PER_METER);
  zn_view_commit_appearance(launcher->zn_view);
  self->view = launcher;
  if (bar) zns_home_apply_bar(self, bar);  // the orb goes up on top of it

  zns_home_push_back(self, launcher);
}

void
zns_home_click_away(struct zns_home *self, struct zns_node *target)
{
  if (self->view == NULL) return;
  struct zns_view *view = target && target->type == ZNS_NODE_VIEW
                              ? target->user_data
                              : NULL;
  // on the tray, or on the bar (its Apps button opens and closes it), or on
  // the keys it is typed in with
  if (view == self->view ||
      (view && (view->is_bar || !zns_view_takes_keyboard(view))))
    return;
  struct zn_view *tray = self->view->zn_view;
  if (tray->impl->close) tray->impl->close(tray);  // the launcher hides
}

/** The room dims while a film plays: the level goes to
 * $XDG_RUNTIME_DIR/zennist-brightness and zennist is told with SIGUSR2,
 * only if its zennist.pid says it understands it ("dim"): to an older one
 * the signal would be fatal, and the session ends with zennist. */
#define THEATRE_ROOM_BRIGHTNESS 0.35f
static void
zns_home_dim_room(bool dim)
{
  static bool dimmed = false;
  if (dim == dimmed) return;
  const char *runtime = getenv("XDG_RUNTIME_DIR");
  if (runtime == NULL) return;
  char path[512];
  snprintf(path, sizeof path, "%s/zennist.pid", runtime);
  FILE *fp = fopen(path, "r");
  if (fp == NULL) return;
  int pid = 0;
  char words[64] = "";
  bool ok = fscanf(fp, "%d %63[^\n]", &pid, words) == 2;
  fclose(fp);
  if (!ok || pid <= 1 || strstr(words, "dim") == NULL) return;

  snprintf(path, sizeof path, "%s/zennist-brightness", runtime);
  fp = fopen(path, "w");
  if (fp == NULL) return;
  fprintf(fp, "%.2f\n", dim ? THEATRE_ROOM_BRIGHTNESS : 1.0f);
  fclose(fp);
  if (kill(pid, SIGUSR2) == 0) dimmed = dim;
}

void
zns_home_handle_view_destroy(struct zns_home *self, struct zns_view *view)
{

  if (view == self->theatre) {
    // the app closed while in theatre: the others come back
    self->theatre = NULL;
    zns_home_dim_room(false);
    if (self->view == NULL && !self->bar.menu_open)
      zns_home_bring_back(self, view);
    return;
  }
  if (view != self->view) return;
  self->view = NULL;
  struct zns_view *bar = zns_home_find_bar();
  if (bar && bar != view) zns_home_apply_bar(self, bar);  // the orb comes down

  // The launcher closed: windows come back (unless a bar menu is open, or
  // a window is in theatre).
  if (!self->bar.menu_open && self->theatre == NULL)
    zns_home_bring_back(self, view);
}

void
zns_home_init(struct zns_home *self, struct wl_event_loop *loop)
{
  self->view = NULL;
  self->animation_timer =
      wl_event_loop_add_timer(loop, zns_home_handle_animation_timer, self);

  memset(&self->bar, 0, sizeof self->bar);
  self->bar.shown = 1.f;
  self->bar.orbs_shown = 1.f;
  self->bar.elevation = BAR_ELEVATION_DEFAULT;
  FILE *file = fopen(zns_home_bar_state_path(), "r");
  float degrees;
  if (file) {
    if (fscanf(file, "%f", &degrees) == 1) {
      self->bar.elevation = zns_home_clamp_elevation(degrees * BAR_DEGREES);
    }
    fclose(file);
  }
}

void
zns_home_fini(struct zns_home *self)
{
  if (self->animation_timer) wl_event_source_remove(self->animation_timer);
  self->animation_timer = NULL;
}

/* Theatre: an app gone fullscreen. Its screen is 2.8 m wide, 2.2 m away,
 * a little above eye level (about a 125" screen), bent around the user. */
#define THEATRE_DISTANCE 2.2f
#define THEATRE_WIDTH 2.8f
#define THEATRE_PIXEL_WIDTH 1920
#define THEATRE_PIXEL_HEIGHT 1080
#define THEATRE_RISE 0.08f

void
zns_home_set_theatre(struct zns_home *self, struct zns_view *view, bool theatre)
{
  struct zn_view *zn_view = view->zn_view;
  if (!zn_view->floating.placed) return;
  zns_overview_close(zn_server_get_singleton()->shell, NULL);

  if (!theatre) {
    if (self->theatre == view) self->theatre = NULL;
    if (self->theatre == NULL) zns_home_dim_room(false);
    zns_home_release_view(view);
    zn_view_set_fullscreen(zn_view, false, NULL, NULL, 0, 0, 0, 0);
    if (self->theatre == NULL && self->view == NULL && !self->bar.menu_open)
      zns_home_bring_back(self, view);
    return;
  }

  if (self->theatre && self->theatre != view) {
    // one screen at a time: the one showing goes back to a window
    struct zns_view *old = self->theatre;
    self->theatre = NULL;
    zn_view_set_fullscreen(old->zn_view, false, NULL, NULL, 0, 0, 0, 0);
  }

  vec3 head, forward;
  zns_home_get_viewer(head, forward);
  forward[1] = 0;
  if (glm_vec3_norm(forward) < 0.1f) glm_vec3_copy((vec3){0, 0, -1}, forward);
  glm_vec3_normalize(forward);

  vec3 center;
  glm_vec3_scale(forward, THEATRE_DISTANCE, center);
  glm_vec3_add(head, center, center);
  center[1] = head[1] + THEATRE_RISE;
  versor rotation;
  glm_quatv(rotation, atan2f(-forward[0], -forward[2]), (vec3){0, 1, 0});

  // not pushed, not gliding: it is the stage, and goes back to where it
  // belongs after
  vec3 rest;
  versor turn;
  float ppm;
  zns_home_get_rest(view, rest, turn, &ppm);
  zns_home_release_view(view);
  zn_view_set_floating_pose(zn_view, rest, turn, ppm);
  self->theatre = view;
  zns_home_dim_room(true);
  zn_view_set_fullscreen(zn_view, true, center, rotation,
      THEATRE_PIXEL_WIDTH / THEATRE_WIDTH, THEATRE_DISTANCE,
      THEATRE_PIXEL_WIDTH, THEATRE_PIXEL_HEIGHT);
  zns_home_push_back(self, view);
}
