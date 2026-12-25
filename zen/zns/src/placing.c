#include <cglm/quat.h>
#include <cglm/vec3.h>
#include <math.h>
#include <string.h>
#include <zen-common.h>

#include "zen/scene.h"
#include "zen/server.h"
#include "zns/home.h"
#include "zns/places.h"
#include "zns/shell.h"
#include "zns/tiling.h"
#include "zns/view.h"

/** Where windows open in the room (zns/view.h). */

#define DEGREES (GLM_PIf / 180.f)

#define FLOATING_DISTANCE 1.1f  // meters in front of the user's eyes
#define FLOATING_DROP 0.12f     // the window's center sits a little low
#define FLOATING_NEAREST 0.6f

// How big windows are: 1100 px per meter reads well on a Quest 2 at ~1.1 m.
// Very large windows are made denser so they never fill the whole view.
#define FLOATING_PIXEL_PER_METER 1100.f
#define FLOATING_MAX_WIDTH 1.3f   // meters
#define FLOATING_MAX_HEIGHT 0.9f  // meters

// The spots tried for a new window: beside straight ahead, and above that.
#define GAP 0.05f               // meters between windows
#define SIDE_STEP 0.035f        // radians, about 2 degrees
#define SIDE_REACH (40.f * DEGREES)  // the window's middle stays within this...
#define SIDE_EDGE (60.f * DEGREES)   // ... and its far edge within this
#define UP_STEP 0.05f           // meters
#define UP_EDGE (32.f * DEGREES)
#define UP_COST 2.f             // looking up is harder than to the side
// covering another window is far worse than any free spot: this many radians
// for one that is all covered
#define COVER_COST 20.f
#define COVER_NEARER 0.08f      // meters in front of a window it covers

#define PANEL_DISTANCE 0.7f  // meters: Atrium's own boxes, nearer than windows
#define PANEL_PIXEL_PER_METER 1450.f
#define PANEL_NEARER 0.04f   // each further one
#define PANEL_HIGHEST (10.f * DEGREES)  // over the orbs, unless that is higher: then...
#define PANEL_OVER_ORB 0.06f            // ... this much in front of them
#define BAR_CLEARANCE 0.044f    // radians (2.5°) between a new window and the top bar
#define CHROME_BELOW 0.045f     // meters of controls under a window (move bar, ×)
#define REMEMBERED_MAX_ANGLE (45.f * DEGREES)  // farther round: not there again
#define OPEN_GLIDE_DISTANCE 0.18f  // a new window starts this far behind its spot
#define OPEN_GLIDE_MS 260

/** Remembered places are only for ordinary app windows (notes keep their own). */
static bool
zns_view_has_place(struct zns_view *self)
{
  return !self->is_bar && !self->is_launcher && !zns_home_is_docked(self) &&
         !zns_view_is_dialog(self) && self->zn_view->floating.placed &&
         strcmp(zns_view_get_app_id(self), "dev.atrium.Note") != 0;
}

void
zns_view_note_place(struct zns_view *self)
{
  if (!zns_view_has_place(self)) return;
  vec3 center;
  versor rotation;
  float ppm;
  zns_home_get_rest(self, center, rotation, &ppm);
  zns_places_note(zns_view_get_app_id(self), center);
}

bool
zns_view_bar_limits(vec3 head, float *above, float *below)
{
  struct zn_server *server = zn_server_get_singleton();
  *above = -INFINITY;
  *below = INFINITY;
  if (server->shell == NULL) return false;
  struct zns_view *bar;
  wl_list_for_each (bar, &server->shell->view_list, link) {
    if (!bar->is_bar || !bar->zn_view->floating.placed) continue;
    vec3 to_bar;
    glm_vec3_sub(bar->zn_view->floating.center, head, to_bar);
    float half = bar->zn_view->floating.size[1] / 2.f;
    float middle = to_bar[1];
    to_bar[1] = 0;
    float distance = glm_vec3_norm(to_bar);
    if (!(distance > 0.05f) || !isfinite(middle) || !isfinite(half)) return false;
    if (middle < 0) {  // down by the hands: windows open above it
      *above = atan2f(middle + half, distance) + BAR_CLEARANCE;
    } else {  // up high: windows open under it
      *below = atan2f(middle - half, distance) - BAR_CLEARANCE;
    }
    return true;
  }
  // no bar yet (the first seconds of a session): where it will go
  float elevation = zns_home_bar_get_elevation(&server->shell->home);
  float half = ZNS_BAR_HALF_ANGLE;
  if (!isfinite(elevation)) return false;
  if (elevation < 0) {
    *above = elevation + half + BAR_CLEARANCE;
  } else {
    *below = elevation - half - BAR_CLEARANCE;
  }
  return true;
}

/** A window as the user sees it: angles from straight ahead, to the right
 * and up, half its size with the gap and the controls around it. */
struct zns_sight {
  float right, up;
  float half_width, half_height;
  float distance;
};

/** The user and the windows already there, for finding a new one's place. */
struct zns_placing {
  struct zns_view *view;
  vec3 head, forward;
  float width, height;  // the new window's, meters
  struct zns_sight others[64];
  int count;
};

static void
zns_placing_look(struct zns_placing *self, vec3 center, float width,
    float height, struct zns_sight *sight)
{
  vec3 to, right = {-self->forward[2], 0, self->forward[0]};
  glm_vec3_sub(center, self->head, to);
  sight->distance = fmaxf(hypotf(to[0], to[2]), 0.05f);
  sight->right =
      atan2f(glm_vec3_dot(to, right), glm_vec3_dot(to, self->forward));
  sight->up = atan2f(to[1], sight->distance);
  sight->half_width = atanf((width + GAP) / 2.f / sight->distance);
  sight->half_height = atanf((height + CHROME_BELOW) / 2.f / sight->distance);
}

static void
zns_placing_init(struct zns_placing *self, struct zns_view *view, float width,
    float height)
{
  struct zn_shell *shell = zn_server_get_singleton()->shell;
  self->view = view;
  self->width = width;
  self->height = height;
  self->count = 0;
  zns_home_get_viewer(self->head, self->forward);

  struct zns_view *other;
  wl_list_for_each (other, &shell->view_list, link) {
    struct zn_view *zn_view = other->zn_view;
    // what fills the wall or the room isn't in the way: it goes behind
    if (other == view || self->count == 64 || other->is_bar ||
        other->is_launcher || zns_home_is_docked(other) ||
        zns_view_is_dialog(other) || !zn_view->floating.placed ||
        zn_view_is_absent(zn_view) || zn_view->fullscreen.active ||
        other->snap.where == ZNS_SNAP_MAXIMIZED)
      continue;
    zns_placing_look(self,
        other->pushed ? other->rest_center : zn_view->floating.center,
        zn_view->floating.size[0], zn_view->floating.size[1],
        &self->others[self->count++]);
  }
}

/** How much of the smaller one is covered if a window is seen like this,
 * summed up; `nearest`: how far away the nearest of those is. */
static float
zns_placing_cover(
    struct zns_placing *self, struct zns_sight *sight, float *nearest)
{
  float covered = 0;
  *nearest = INFINITY;
  for (int i = 0; i < self->count; i++) {
    struct zns_sight *other = &self->others[i];
    float apart = fabsf(remainderf(other->right - sight->right, 2 * GLM_PIf));
    float x = other->half_width + sight->half_width - apart;
    float y = other->half_height + sight->half_height -
              fabsf(other->up - sight->up);
    if (x <= 0.001f || y <= 0.001f) continue;
    x = fminf(x, 2 * fminf(other->half_width, sight->half_width));
    y = fminf(y, 2 * fminf(other->half_height, sight->half_height));
    covered += x * y / 4.f /
               fminf(other->half_width * other->half_height,
                   sight->half_width * sight->half_height);
    *nearest = fminf(*nearest, other->distance);
  }
  return covered;
}

/** Keeps a window clear of the bar as the user sees it. Below eye level
 * (where it normally lives) a window's bottom edge, controls and all, stays
 * above the bar's top, never down by the floor; above eye level its top edge
 * stays under the bar. Either way the user can drag it there after. */
static void
zns_placing_clear_bar(struct zns_placing *self, vec3 center, bool over_orbs)
{
  struct zn_server *server = zn_server_get_singleton();
  float *head = self->head;
  vec3 to_center;
  glm_vec3_sub(center, head, to_center);
  to_center[1] = 0;
  float reach = glm_vec3_norm(to_center);
  float half_height = self->height / 2.f;
  float above, below;
  if (!zns_view_bar_limits(head, &above, &below)) return;
  if (isfinite(above)) {
    float lowest = head[1] + reach * tanf(above) + half_height + CHROME_BELOW;
    // the agents' orbs docked on the bar stand taller than it: a window
    // that would be behind one opens above it instead
    float azimuth = atan2f(to_center[0], -to_center[2]);
    float my_half = reach > 0.05f ? atanf(self->width / 2.f / reach) : 0.f;
    struct zns_view *orb;
    wl_list_for_each (orb, &server->shell->view_list, link) {
      if (!over_orbs || orb == self->view ||
          !orb->zn_view->floating.placed || !zns_home_is_docked(orb))
        continue;
      vec3 to_orb;
      glm_vec3_sub(orb->zn_view->floating.center, head, to_orb);
      float top = to_orb[1] + orb->zn_view->floating.size[1] / 2.f;
      to_orb[1] = 0;
      float distance = glm_vec3_norm(to_orb);
      // an opened-up panel reaching eye level isn't stepped over: the
      // window would go too high (it's in front of the panel anyway)
      if (!(distance > 0.05f) || !isfinite(top) || top >= 0) continue;
      float orb_half = atanf(orb->zn_view->floating.size[0] / 2.f / distance);
      float apart = fabsf(
          remainderf(atan2f(to_orb[0], -to_orb[2]) - azimuth, 2 * GLM_PIf));
      if (apart >= my_half + orb_half) continue;  // not in the way
      float angle = atan2f(top, distance) + BAR_CLEARANCE;
      lowest = fmaxf(
          lowest, head[1] + reach * tanf(angle) + half_height + CHROME_BELOW);
    }
    if (center[1] < lowest) center[1] = lowest;
  }
  if (isfinite(below)) {
    float highest = head[1] + reach * tanf(below) - half_height;
    if (center[1] > highest) center[1] = highest;
  }
}

/**
 * Tidy placement: windows sit side by side on an arc around the user, all at
 * the same distance and height, facing them. A new one takes the free place
 * nearest to straight ahead, to the right, to the left, or above; the others
 * stay where they are. With none left it goes where it covers the least, a
 * little nearer.
 */
static void
zns_placing_find(struct zns_placing *self, vec3 center)
{
  vec3 right = {-self->forward[2], 0, self->forward[0]};
  float half_width = atanf((self->width + GAP) / 2.f / FLOATING_DISTANCE);
  int steps = (int)(SIDE_REACH / SIDE_STEP);
  float best = INFINITY;
  for (int i = 0; i <= 2 * steps; i++) {  // 0, right, left, further right...
    float angle = (i + 1) / 2 * SIDE_STEP * (i % 2 ? 1.f : -1.f);
    if (i > 0 && fabsf(angle) + half_width > SIDE_EDGE) break;
    vec3 direction;
    glm_vec3_scale(self->forward, cosf(angle), direction);
    glm_vec3_muladds(right, sinf(angle), direction);

    for (int j = 0;; j++) {
      vec3 spot;
      glm_vec3_copy(self->head, spot);
      glm_vec3_muladds(direction, FLOATING_DISTANCE, spot);
      spot[1] -= FLOATING_DROP;
      zns_placing_clear_bar(self, spot, true);
      spot[1] += j * UP_STEP;
      float top = spot[1] - self->head[1] + self->height / 2.f;
      if (j > 0 && atanf(top / FLOATING_DISTANCE) > UP_EDGE) break;

      struct zns_sight sight;
      zns_placing_look(self, spot, self->width, self->height, &sight);
      float distance;
      float covered = zns_placing_cover(self, &sight, &distance);
      float cost = fabsf(angle) + covered * COVER_COST +
                   UP_COST * atanf(j * UP_STEP / FLOATING_DISTANCE);
      if (cost > best - 1e-4f) continue;
      best = cost;
      distance = glm_clamp(
          distance - COVER_NEARER, FLOATING_NEAREST, FLOATING_DISTANCE);
      glm_vec3_muladds(direction, distance - FLOATING_DISTANCE, spot);
      glm_vec3_copy(spot, center);
    }
  }
}

/** Where this app's window was last, like a window left on the left wall
 * staying there: if that spot is still in comfortable view and free. */
static bool
zns_placing_recall(struct zns_placing *self, vec3 center)
{
  struct zns_sight sight;
  float nearest;
  if (!zns_places_recall(zns_view_get_app_id(self->view), center)) return false;
  zns_placing_look(self, center, self->width, self->height, &sight);
  return sight.distance > 0.45f && sight.distance < 3.f &&
         fabsf(sight.right) < REMEMBERED_MAX_ANGLE &&
         zns_placing_cover(self, &sight, &nearest) == 0;
}

/** Comes forward to center, from where it was or a little behind there. */
static void
zns_view_glide_open(struct zns_view *self, vec3 center, versor rotation,
    float pixel_per_meter, float behind)
{
  struct zn_shell *shell = zn_server_get_singleton()->shell;
  struct zn_view *view = self->zn_view;
  vec3 from;
  if (view->floating.placed) {
    glm_vec3_copy(view->floating.center, from);
  } else {
    glm_quat_rotatev(rotation, (vec3){0, 0, -behind}, from);
    glm_vec3_add(center, from, from);
  }
  zns_home_release_view(self);
  zn_view_set_floating_pose(view, from, rotation, pixel_per_meter);
  if (!shell->settings.animations) view->floating.appear_start_msec = 0;
  zn_view_commit_appearance(view);
  zns_home_animate(&shell->home, self, center, OPEN_GLIDE_MS);
}

/** Atrium's own boxes, straight ahead: nearer than any window, clear of the
 * bar. One more of them opens a little nearer still. */
static void
zns_view_place_panel(struct zns_view *self)
{
  struct zn_shell *shell = zn_server_get_singleton()->shell;
  struct zns_placing placing;
  struct wlr_fbox fbox;
  zn_view_get_surface_fbox(self->zn_view, &fbox);
  zns_placing_init(&placing, self, fbox.width / PANEL_PIXEL_PER_METER,
      fbox.height / PANEL_PIXEL_PER_METER);

  float distance = PANEL_DISTANCE;
  struct zns_view *other;
  wl_list_for_each (other, &shell->view_list, link) {
    if (other != self && other->zn_view->floating.placed &&
        !zn_view_is_absent(other->zn_view) &&
        zns_view_get_panel_place(other) == ZNS_PANEL_FRONT &&
        zns_view_get_parent(other) == NULL)
      distance -= PANEL_NEARER;
  }
  vec3 center;
  versor rotation;
  float yaw = atan2f(-placing.forward[0], -placing.forward[2]);
  zns_home_get_pose_around(placing.head, yaw, 0, distance, center, rotation);
  zns_placing_clear_bar(&placing, center, true);
  if (center[1] - placing.head[1] > distance * tanf(PANEL_HIGHEST)) {
    // a tall one would be too high to read there: it covers the orbs
    distance -= PANEL_OVER_ORB;
    zns_home_get_pose_around(placing.head, yaw, 0, distance, center, rotation);
    zns_placing_clear_bar(&placing, center, false);
  }
  zns_view_glide_open(
      self, center, rotation, PANEL_PIXEL_PER_METER, PANEL_NEARER);
}

float
zns_view_get_density(float width, float height)
{
  return fmaxf(FLOATING_PIXEL_PER_METER,
      fmaxf(width / FLOATING_MAX_WIDTH, height / FLOATING_MAX_HEIGHT));
}

void
zns_view_place_in_front(struct zns_view *self)
{
  struct zn_server *server = zn_server_get_singleton();
  struct zn_shell *shell = server->shell;
  struct zn_view *view = self->zn_view;

  if (self->is_launcher) {
    zns_home_place(&shell->home, self);
    zn_scene_set_focused_view(server->scene, view);
    return;
  }
  if (self->is_bar) {
    zns_home_place_bar(self);
    return;
  }
  if (zns_home_is_docked(self)) {  // Atrium rides on the bar
    zns_home_follow_head(&shell->home);
    if (view->floating.placed) return;
  }
  // pinned by the user: "bring it here" doesn't move it
  if (view->floating.placed && view->floating.locked) return;
  if (view->fullscreen.active) return;  // a theatre screen stays put
  if (zns_panels_place(shell, self) || zns_dialogs_place(self)) return;
  if (zns_view_is_dialog(self)) {
    zns_view_place_panel(self);
    return;
  }
  if (self->snap.where != ZNS_SNAP_NONE) {  // on the wall: still there
    zns_desktop_snap(shell, self, self->snap.where);
    return;
  }

  struct wlr_fbox fbox;
  zn_view_get_surface_fbox(view, &fbox);
  float ppm = zns_view_get_density(fbox.width, fbox.height);

  struct zns_placing placing;
  zns_placing_init(&placing, self, fbox.width / ppm, fbox.height / ppm);
  vec3 center;
  if (view->floating.placed || !zns_placing_recall(&placing, center))
    zns_placing_find(&placing, center);
  zns_placing_clear_bar(&placing, center, true);

  // turned toward the user, upright
  versor rotation;
  glm_quatv(rotation,
      atan2f(placing.head[0] - center[0], placing.head[2] - center[2]),
      (vec3){0, 1, 0});
  self->snap.wall_pixel_per_meter = ppm;
  zns_view_glide_open(self, center, rotation, ppm, OPEN_GLIDE_DISTANCE);
  zns_desktop_note_used(shell);
  zns_desktop_restack(shell, false);  // what fills the wall goes behind it

  // with tiling on, the new window gets its tile right after
  zns_tiling_schedule(shell);
  if (view->maximize_status.maximized) zns_desktop_adopt_maximized(shell, self);
}
