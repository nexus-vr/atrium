#include "zns/desktop.h"

#include <cglm/quat.h>
#include <cglm/vec2.h>
#include <cglm/vec3.h>
#include <math.h>
#include <sys/param.h>
#include <wlr/util/edges.h>
#include <zen-common.h>

#include "zen/appearance/view.h"
#include "zen/cursor.h"
#include "zen/protocols/windows.h"
#include "zen/scene.h"
#include "zen/screen/xwayland.h"
#include "zen/server.h"
#include "zen/shell/shell.h"
#include "zen/xr-input.h"
#include "zns/frame.h"
#include "zns/home.h"
#include "zns/lock.h"
#include "zns/overview.h"
#include "zns/ray-grab/default.h"
#include "zns/ray-grab/view-resize.h"
#include "zns/shell.h"
#include "zns/view.h"

// the wall windows snap to, meters
#define WALL_WIDTH 2.6f
#define WALL_HEIGHT 1.0f
#define WALL_MAX_WIDTH 1.9f  // a maximized window: all of it in view
// ... and a top or bottom half: apps cap a window at the monitor's 1920 px
#define WALL_HALF_WIDTH 1.75f
// the wall stays where it is while the user still faces it (so two halves
// meet), and comes along once they have turned or walked away
#define WALL_KEEP_ANGLE (30.f * GLM_PIf / 180.f)
#define WALL_KEEP_DISTANCE 0.4f
#define SPLIT_LEAST 0.25f  // a half keeps this share of the wall
#define RESTORE_MS 280
#define PASSING_MS 500  // the keyboard stays that long: the window is used
// windows in front of each other are this share of their distance apart
#define STACK_GAP 0.07f
// a window comes no nearer than this share of the wall's distance: the bar
// and Atrium's own boxes stay in front
#define STACK_NEAREST 0.5f
#define STEP 0.08f  // meters between windows that are raised or lowered
#define STEP_NEAREST 0.4f
#define STEP_FARTHEST 4.f
#define LIFT_MARGIN 0.01f  // a window behind this one, but as near as that
#define CLICK_MSEC 700     // nothing moves under the ray between two clicks

const char *const zns_snap_names[ZNS_SNAP_COUNT] = {"none", "left", "right",
    "top", "bottom", "top-left", "top-right", "bottom-left", "bottom-right",
    "max"};

bool
zns_desktop_is_app(struct zns_view *view)
{
  return !view->is_bar && !view->is_launcher &&
         !zns_home_is_assistant(view->zn_view) && !zns_view_is_panel(view) &&
         !zns_lock_is_panel(view->zn_view);
}

/** Shown on every workspace. */
static bool
zns_desktop_is_everywhere(struct zns_view *view)
{
  return view->sticky || !zns_desktop_is_app(view);
}

static void
zns_desktop_changed(struct zns_view *view)
{
  view->zn_view->appearance_damage |= ZNA_VIEW_DAMAGE_GEOMETRY;
  zn_view_commit_appearance(view->zn_view);
}

// the order in which windows were used (zns_view::focused_at, raised_at): up
// when one is, down when one is lowered
static uint64_t last_use = 1000000, first_use = 1000000;

void
zns_desktop_note_used(struct zn_shell *shell)
{
  struct zn_view *focused = zn_server_get_singleton()->scene->focused_view;
  if (zns_overview_is_open(shell) || zns_desktop_is_passing(shell)) return;
  struct zns_view *view, *used = zns_desktop_find(shell, focused);
  if (shell->focus.lent != focused) shell->focus.lent = NULL;
  if (used == NULL) return;
  used->attention = zns_view_get_root(used)->attention = false;
  uint64_t focus = 0, front = 0;
  wl_list_for_each (view, &shell->view_list, link) {
    focus = MAX(focus, view->focused_at);
    front = MAX(front, view->raised_at);
  }
  if (used->focused_at == 0 || used->focused_at < focus)
    used->focused_at = ++last_use;
  if (shell->focus.lent || (used->raised_at > 0 && used->raised_at == front))
    return;
  used->raised_at = ++last_use;
  zns_view_get_root(used)->comes_up = true;
}

/** The window used last among those shown (never `except`), or none. */
void
zns_desktop_focus_next(struct zn_shell *shell, struct zns_view *except)
{
  struct zns_view *view, *latest = NULL;
  bool open = zns_overview_is_open(shell) &&
              shell->overview.mode != ZNS_OVERVIEW_BESIDE;
  wl_list_for_each (view, &shell->view_list, link) {
    if (view == except || open || !zns_desktop_is_app(view)) continue;
    if (zn_view_is_absent(view->zn_view) || view->focused_at == 0) continue;
    if (latest == NULL || view->focused_at > latest->focused_at) latest = view;
  }
  shell->desktop.fell_to = latest ? latest->zn_view : NULL;
  shell->desktop.fell_msec = zn_server_now_msec();
  zn_scene_set_focused_view(
      zn_server_get_singleton()->scene, shell->desktop.fell_to);
}

bool
zns_desktop_is_passing(struct zn_shell *shell)
{
  return shell->desktop.fell_to ==
             zn_server_get_singleton()->scene->focused_view &&
         zn_server_now_msec() - shell->desktop.fell_msec < PASSING_MS;
}

static void
zns_desktop_handle_focus_idle(void *data)
{
  struct zn_shell *shell = data;
  struct zn_server *server = zn_server_get_singleton();
  shell->desktop.focus_idle = NULL;
  if (server->screen_locked) return;
  if (server->scene->focused_view != NULL && !zns_desktop_is_passing(shell))
    return;
  if (zns_overview_is_open(shell) || shell->home.view) return;
  zns_desktop_focus_next(shell, NULL);
}

void
zns_desktop_schedule_focus_next(struct zn_shell *shell)
{
  if (shell->desktop.focus_idle) return;
  shell->desktop.focus_idle =
      wl_event_loop_add_idle(zn_server_get_singleton()->loop,
          zns_desktop_handle_focus_idle, shell);
}

void
zns_desktop_fini(struct zn_shell *shell)
{
  if (shell->desktop.focus_idle)
    wl_event_source_remove(shell->desktop.focus_idle);
  shell->desktop.focus_idle = NULL;
}

void
zns_desktop_forget(struct zn_shell *shell, struct zns_view *view)
{
  for (int w = 0; w < ZNS_WORKSPACE_MAX; w++) {
    for (int i = 0; i < ZNS_TILE_MAX; i++) {
      if (shell->desktop.saved[w].members[i] == view)
        shell->desktop.saved[w].members[i] = NULL;
    }
  }
}

/* --- minimize ------------------------------------------------------------- */

void
zns_desktop_set_minimized(
    struct zn_shell *shell, struct zns_view *view, bool minimized)
{
  struct zn_server *server = zn_server_get_singleton();
  struct zn_view *zn_view = view->zn_view;
  // in the overview it is shown either way, for the time being
  bool *now = view->overview.in ? &view->overview.was_minimized
                                : &zn_view->floating.minimized;
  if (!zns_desktop_is_app(view) || *now == minimized) return;

  if (minimized) {
    if (zn_view->fullscreen.active) {
      zns_home_set_theatre(&shell->home, view, false);
      now = &zn_view->floating.minimized;
    }
    zn_view->impl->close_popups(zn_view);
  }
  *now = minimized;
  zn_xwayland_view_set_minimized(zn_view, minimized);
  zns_desktop_changed(view);
  struct zns_view *dialog;  // its dialogs go and come back with it
  wl_list_for_each (dialog, &shell->view_list, link) {
    if (dialog != view && zns_view_get_parent(dialog) == view)
      zns_desktop_set_minimized(shell, dialog, minimized);
  }
  if (!minimized) zn_view_play_appear(zn_view);
  if (!minimized)
    zns_desktop_schedule_focus_next(shell);
  else if (server->scene->focused_view == zn_view)
    zns_desktop_focus_next(shell, view);
  zns_overview_refresh(shell);
  zns_tiling_schedule(shell);
  zns_ray_grab_refresh();
}

/* --- in front or behind --------------------------------------------------- */

/** A window's face, without its shadow. */
struct zns_desktop_face {
  mat4 corner;  // the space of its top-left corner: x right, y up
  float width, height;
};

static void
zns_desktop_get_face(struct zns_view *view, struct zns_desktop_face *face)
{
  struct wlr_box box;
  vec3 center, corner;
  versor rotation;
  float ppm;
  view->zn_view->impl->get_window_geom(view->zn_view, &box);
  zns_home_get_goal(view, center, rotation, &ppm);
  zns_view_get_corner(view, corner);
  glm_vec3_scale(
      corner, view->zn_view->floating.pixel_per_meter / ppm, corner);
  glm_translate_make(face->corner, center);
  glm_quat_rotate(face->corner, rotation, face->corner);
  glm_translate(face->corner, corner);
  face->width = box.width / ppm;
  face->height = box.height / ppm;
}

/** zns_desktop_overlap, by some spots of `other`. */
static bool
zns_desktop_overlap_spots(vec3 head, struct zns_desktop_face *face,
    struct zns_desktop_face *other, float *nearest, float *farthest)
{
  mat4 into;
  vec3 eye;
  *nearest = INFINITY;
  *farthest = 0;
  glm_mat4_inv(face->corner, into);
  glm_mat4_mulv3(into, head, 1, eye);
  if (eye[2] < 0.1f) return false;  // seen from the side, or from behind
  for (int i = 0; i < 25; i++) {  // the lines of sight to 5 by 5 of its spots
    vec3 spot = {
        other->width * (i % 5) / 4.f, -other->height * (i / 5) / 4.f, 0};
    glm_mat4_mulv3(other->corner, spot, 1, spot);
    glm_mat4_mulv3(into, spot, 1, spot);
    float share = 1.f - spot[2] / eye[2];
    if (share <= 0) continue;
    float x = eye[0] + (spot[0] - eye[0]) / share;
    float y = eye[1] + (spot[1] - eye[1]) / share;
    if (x < 0 || x > face->width || y > 0 || y < -face->height) continue;
    *nearest = fminf(*nearest, share);
    *farthest = fmaxf(*farthest, share);
  }
  return *farthest > 0;
}

/**
 * Whether two windows overlap as seen from `head`. How far away `other` is
 * there, as a share of the distance to `face`: from the nearest spot to the
 * farthest.
 */
static bool
zns_desktop_overlap(vec3 head, struct zns_desktop_face *face,
    struct zns_desktop_face *other, float *nearest, float *farthest)
{
  float near, far;  // the other way round
  bool overlap =
      zns_desktop_overlap_spots(head, face, other, nearest, farthest);
  if (!zns_desktop_overlap_spots(head, other, face, &near, &far))
    return overlap;
  *nearest = fminf(*nearest, 1.f / far);
  *farthest = fmaxf(*farthest, 1.f / near);
  return true;
}

float
zns_desktop_get_share(struct zns_view *view)
{
  return view->snap.wall_pixel_per_meter /
         view->zn_view->floating.pixel_per_meter;
}

/** When it was used last, or one of its dialogs, or one that shares the wall
 * with it. */
static uint64_t
zns_desktop_get_use(struct zn_shell *shell, struct zns_view *view)
{
  bool shares = shell->settings.raise_tile_group &&
                zns_desktop_get_inner_edges(view) != 0;
  uint64_t used = 0;
  struct zns_view *other;
  wl_list_for_each (other, &shell->view_list, link) {
    struct zns_view *window = zns_view_get_root(other);
    if (other != view && !zns_view_is_dialog_of(other, view) &&
        !(shares && zns_desktop_get_inner_edges(window) != 0 &&
            !zn_view_is_absent(window->zn_view)))
      continue;
    if (other->zn_view == zn_server_get_singleton()->scene->focused_view &&
        !shell->focus.lent)
      return UINT64_MAX;
    used = MAX(used, other->raised_at);
  }
  return used;
}

/** Whether `other` belongs in front of this window, last used at `used`: it is
 * kept above, or was used later. */
static bool
zns_desktop_comes_before(
    struct zns_view *other, struct zns_view *view, uint64_t used)
{
  bool above = zns_view_get_root(other)->above;
  return above != view->above ? above : other->raised_at > used;
}

/** ... and what it should be: in front of the windows it overlaps, but behind
 * those that come before it. `face` is the window where its share is
 * `share`. */
static float
zns_desktop_find_share(struct zn_shell *shell, struct zns_view *view,
    struct zns_desktop_face *face, float share)
{
  float front = 1.f, back = 0;
  uint64_t used = zns_desktop_get_use(shell, view);
  struct zns_view *other;
  wl_list_for_each (other, &shell->view_list, link) {
    bool agent = other->dock.undocked;  // an orb the user put there
    if (other == view || !(agent || zns_desktop_is_app(other)) ||
        !other->zn_view->floating.placed || zn_view_is_absent(other->zn_view) ||
        zns_view_is_dialog_of(other, view))
      continue;
    struct zns_desktop_face others;
    float nearest, farthest;
    zns_desktop_get_face(other, &others);
    if (!zns_desktop_overlap(
            shell->desktop.wall_head, face, &others, &nearest, &farthest))
      continue;
    float scale = share;
    if (other->snap.where != ZNS_SNAP_NONE)  // as if it were on the wall
      scale /= zns_desktop_get_share(other);
    if (zns_desktop_comes_before(other, view, used))
      back = fmaxf(back, farthest * scale * (1.f + STACK_GAP));
    else if (!agent)
      front = fminf(front, nearest * scale * (1.f - STACK_GAP));
  }
  return fmaxf(fmaxf(front, STACK_NEAREST), back);
}

/** Not on the wall or in the grid, nor pinned: it can go nearer or farther. */
static bool
zns_desktop_rests_anywhere(struct zn_shell *shell, struct zns_view *view)
{
  struct zn_view *zn_view = view->zn_view;
  return zns_desktop_is_app(view) && zns_view_get_parent(view) == NULL &&
         zn_view->floating.placed && !zn_view_is_absent(zn_view) &&
         !zn_view->floating.locked && !zn_view->fullscreen.active &&
         view->snap.where == ZNS_SNAP_NONE && !zns_tiling_has(shell, view);
}

/** A window that was in front of others goes back to its own place. */
static void
zns_desktop_put_back(struct zn_shell *shell, struct zns_view *view)
{
  if (!view->lift.on) return;
  view->lift.on = false;
  zns_home_animate_pose(&shell->home, view, view->lift.center,
      view->zn_view->floating.rotation, view->lift.pixel_per_meter,
      RESTORE_MS);
}

/** A window that rests anywhere comes in front of those that cover it, no
 * nearer than that takes. */
static void
zns_desktop_lift(struct zn_shell *shell, struct zns_view *view, uint64_t used)
{
  struct zns_view *other;
  vec3 head, forward, center;
  versor rotation;
  float ppm, covered = INFINITY;
  struct zns_desktop_face face, others;
  zns_home_get_viewer(head, forward);
  zns_home_get_goal(view, center, rotation, &ppm);
  zns_desktop_get_face(view, &face);
  wl_list_for_each (other, &shell->view_list, link) {
    float nearest, farthest;
    // (one on the wall gives way itself)
    if (zns_view_get_root(other) == view || !zns_desktop_is_app(other) ||
        !other->zn_view->floating.placed || zn_view_is_absent(other->zn_view) ||
        zns_view_get_root(other)->snap.where != ZNS_SNAP_NONE ||
        zns_desktop_comes_before(other, view, used))
      continue;
    zns_desktop_get_face(other, &others);
    if (zns_desktop_overlap(head, &face, &others, &nearest, &farthest))
      covered = fminf(covered, nearest);
  }
  float distance = glm_vec3_distance(head, center);
  float to = fmaxf(covered * distance - STEP, STEP_NEAREST);
  if (covered > 1.f + LIFT_MARGIN || to > distance - LIFT_MARGIN) return;
  if (!view->lift.on) {
    glm_vec3_copy(center, view->lift.center);
    view->lift.pixel_per_meter = ppm;
    view->lift.on = true;
  }
  glm_vec3_lerp(head, center, to / distance, center);
  zns_home_animate_pose(&shell->home, view, center, rotation,
      ppm * distance / to, RESTORE_MS);
}

/** ... those that should: the one that is used from now on, then those kept
 * above. (One that the user carried stays where it was let go.) */
static void
zns_desktop_lift_windows(struct zn_shell *shell)
{
  struct zns_view *view, *each;
  uint64_t last = 0, used;
  wl_list_for_each (each, &shell->view_list, link) {
    if (zns_desktop_is_app(each) && !zn_view_is_absent(each->zn_view))
      last = MAX(last, each->raised_at);
  }
  for (int round = 0; round < 3; round++) {
    wl_list_for_each (view, &shell->view_list, link) {
      if (!zns_desktop_rests_anywhere(shell, view) ||
          (view->animation.active && view->animation.corner))
        continue;
      used = zns_desktop_get_use(shell, view);
      if (round == 0 && !view->above && used < last)
        zns_desktop_put_back(shell, view);
      if ((round == 1 && !view->above && used >= last && view->comes_up) ||
          (round == 2 && view->above)) {
        zns_desktop_lift(shell, view, used);
        view->comes_up = false;
      }
    }
  }
}

void
zns_desktop_restack(struct zn_shell *shell, bool now)
{
  struct zn_server *server = zn_server_get_singleton();
  struct zn_ray *ray = server->scene->ray;
  // not while the trigger holds something, nor while windows aren't in their
  // places: overview, launcher, a bar menu, theatre
  if (server->screen_locked || zns_overview_is_open(shell) ||
      shell->home.view || shell->home.theatre || shell->home.bar.menu_open ||
      (ray && ray->grab != ray->default_grab))
    return;

  if (now || zn_server_now_msec() - shell->desktop.clicked_msec > CLICK_MSEC)
    zns_desktop_lift_windows(shell);

  struct zns_view *view;
  wl_list_for_each (view, &shell->view_list, link) {
    if (view->snap.where == ZNS_SNAP_NONE || view->animation.active ||
        zn_view_is_absent(view->zn_view) || view->zn_view->floating.locked)
      continue;
    struct zns_desktop_face face;
    zns_desktop_get_face(view, &face);
    float share = zns_desktop_get_share(view);
    float times = zns_desktop_find_share(shell, view, &face, share) / share;
    if (fabsf(times - 1.f) < 0.01f) continue;
    // along the line of sight: it looks the same size
    struct zn_view *zn_view = view->zn_view;
    vec3 center;
    glm_vec3_lerp(
        shell->desktop.wall_head, zn_view->floating.center, times, center);
    zns_home_animate_pose(&shell->home, view, center,
        zn_view->floating.rotation, zn_view->floating.pixel_per_meter / times,
        RESTORE_MS);
  }
}

/** One that rests anywhere: STEP nearer than all it overlaps, or farther. */
static void
zns_desktop_step(struct zn_shell *shell, struct zns_view *view, bool nearer)
{
  if (!zns_desktop_rests_anywhere(shell, view) || zns_overview_is_open(shell))
    return;
  zns_desktop_put_back(shell, view);
  vec3 head, forward, center, at;
  versor rotation;
  float ppm;
  zns_home_get_viewer(head, forward);
  zns_home_get_goal(view, center, rotation, &ppm);
  struct zns_desktop_face face, others;
  zns_desktop_get_face(view, &face);
  float distance = glm_vec3_distance(head, center);
  float to = distance, dialogs = 0;
  struct zns_view *other;
  wl_list_for_each (other, &shell->view_list, link) {
    float nearest, farthest;
    if (other == view || !zns_desktop_is_app(other) ||
        !other->zn_view->floating.placed || zn_view_is_absent(other->zn_view))
      continue;
    if (zns_view_is_dialog_of(other, view)) {  // they come along, in front
      zns_home_get_goal(other, at, rotation, &ppm);
      dialogs = fmaxf(dialogs, distance - glm_vec3_distance(head, at));
      continue;
    }
    zns_desktop_get_face(other, &others);
    if (!zns_desktop_overlap(head, &face, &others, &nearest, &farthest))
      continue;
    to = nearer ? fminf(to, nearest * distance - STEP)
                : fmaxf(to, farthest * distance + STEP);
  }
  if (to == distance) return;
  to = nearer ? fmaxf(to, STEP_NEAREST) : fminf(to + dialogs, STEP_FARTHEST);
  if ((to < distance) != nearer) return;
  glm_vec3_lerp(head, center, to / distance, center);
  zns_home_animate(&shell->home, view, center, RESTORE_MS);
}

void
zns_desktop_raise(struct zn_shell *shell, struct zns_view *view)
{
  zns_desktop_step(shell, zns_view_get_root(view), true);
}

void
zns_desktop_lower(struct zn_shell *shell, struct zns_view *view)
{
  view = zns_view_get_root(view);
  if (!zns_desktop_is_app(view) || zn_view_is_absent(view->zn_view)) return;
  zns_desktop_step(shell, view, false);
  struct zn_view *focused = zn_server_get_singleton()->scene->focused_view;
  struct zns_view *each;
  bool had_focus = false;
  wl_list_for_each (each, &shell->view_list, link) {
    if (zns_view_get_root(each) != view) continue;
    if (each->focused_at > 0)
      each->focused_at = each->raised_at = --first_use;
    had_focus = had_focus || each->zn_view == focused;
  }
  if (had_focus) zns_desktop_focus_next(shell, NULL);  // as GNOME does
}

void
zns_desktop_set_above(struct zn_shell *shell, struct zns_view *view, bool above)
{
  view = zns_view_get_root(view);
  if (!zns_desktop_is_app(view)) return;
  view->above = above;
  zns_frame_update(view);
  zns_desktop_restack(shell, true);
}

/* --- maximize and snap ---------------------------------------------------- */

void
zns_desktop_update_wall(struct zn_shell *shell)
{
  struct zn_server *server = zn_server_get_singleton();
  struct zns_desktop *self = &shell->desktop;
  vec3 head = {0, 1.1f, 0}, forward = {0, 0, -1};
  versor rotation;
  if (zn_xr_input_get_head_pose(server->xr_input, head, rotation))
    glm_quat_rotatev(rotation, forward, forward);
  forward[1] = 0;
  if (glm_vec3_norm(forward) < 0.1f) glm_vec3_copy((vec3){0, 0, -1}, forward);
  glm_vec3_normalize(forward);

  if (self->has_wall) {
    bool in_use = false;
    struct zns_view *view;
    wl_list_for_each (view, &shell->view_list, link) {
      if (view->snap.where != ZNS_SNAP_NONE &&
          !zn_view_is_absent(view->zn_view))
        in_use = true;
    }
    float facing = glm_vec3_dot(forward, self->wall_forward);
    if (in_use && facing > cosf(WALL_KEEP_ANGLE) &&
        glm_vec3_distance(head, self->wall_head) < WALL_KEEP_DISTANCE)
      return;
  }
  self->has_wall = true;
  self->split[0] = self->split[1] = 0.5f;
  glm_vec3_copy(head, self->wall_head);
  glm_vec3_copy(forward, self->wall_forward);
}

static void
zns_desktop_restore(struct zn_shell *shell, struct zns_view *view)
{
  if (view->snap.where == ZNS_SNAP_NONE) return;

  if (view->snap.was_tiled && zns_tiling_is_enabled(shell)) {
    zns_desktop_take_off(view);
    zns_tiling_set_untiled(shell, view, false);  // back to its tile
    zns_tiling_schedule(shell);
    return;
  }
  view->untiled = view->snap.was_untiled;
  zns_home_release_view(view);
  zns_desktop_pull_off(view);
  zns_home_animate_corner(&shell->home, view, view->snap.corner,
      view->snap.rotation, RESTORE_MS);
  view->comes_up = true;
}

void
zns_desktop_note_rest(struct zn_shell *shell, struct zns_view *view)
{
  struct zn_view *zn_view = view->zn_view;
  if (view->snap.where != ZNS_SNAP_NONE || view->shrunk != 1) return;
  vec3 center, corner;
  zns_home_get_rest(
      view, center, view->snap.rotation, &view->snap.pixel_per_meter);
  zns_view_get_corner(view, corner);
  glm_vec3_scale(corner,
      zn_view->floating.pixel_per_meter / view->snap.pixel_per_meter, corner);
  glm_quat_rotatev(view->snap.rotation, corner, corner);
  glm_vec3_add(center, corner, view->snap.corner);
  view->snap.width = view->area.width;
  view->snap.height = view->area.height;
  view->snap.was_untiled = view->untiled;
  view->snap.was_tiled = zns_tiling_has(shell, view);
}

/** The part of the wall for `where`, and the wall. */
static void
zns_desktop_get_tile(struct zn_shell *shell, enum zns_snap where,
    struct zns_tile *tile, struct zns_tiling_wall *wall)
{
  const float *split = shell->desktop.split;
  wall->width = WALL_WIDTH;
  wall->height = WALL_HEIGHT;
  glm_vec3_copy(shell->desktop.wall_head, wall->head);
  glm_vec3_copy(shell->desktop.wall_forward, wall->forward);

  *tile = (struct zns_tile){0, 0, WALL_WIDTH, WALL_HEIGHT};
  switch (where) {
    case ZNS_SNAP_MAXIMIZED:
      tile->x = (WALL_WIDTH - WALL_MAX_WIDTH) / 2.f;
      tile->w = WALL_MAX_WIDTH;
      break;
    case ZNS_SNAP_RIGHT:
    case ZNS_SNAP_TOP_RIGHT:
    case ZNS_SNAP_BOTTOM_RIGHT:
      tile->x = WALL_WIDTH * split[0];
      tile->w = WALL_WIDTH - tile->x;
      break;
    case ZNS_SNAP_LEFT:
    case ZNS_SNAP_TOP_LEFT:
    case ZNS_SNAP_BOTTOM_LEFT:
      tile->w = WALL_WIDTH * split[0];
      break;
    default:  // top, bottom
      tile->x = (WALL_WIDTH - WALL_HALF_WIDTH) / 2.f;
      tile->w = WALL_HALF_WIDTH;
      break;
  }
  switch (where) {
    case ZNS_SNAP_BOTTOM:
    case ZNS_SNAP_BOTTOM_LEFT:
    case ZNS_SNAP_BOTTOM_RIGHT:
      tile->y = WALL_HEIGHT * split[1];
      tile->h = WALL_HEIGHT - tile->y;
      break;
    case ZNS_SNAP_TOP:
    case ZNS_SNAP_TOP_LEFT:
    case ZNS_SNAP_TOP_RIGHT:
      tile->h = WALL_HEIGHT * split[1];
      break;
    default:
      break;
  }
}

float
zns_desktop_get_spot(struct zn_shell *shell, struct zns_view *view,
    enum zns_snap where, vec3 corner, versor rotation, vec2 size)
{
  struct zns_tile tile;
  struct zns_tiling_wall wall;
  zns_desktop_get_tile(shell, where, &tile, &wall);
  zns_tiling_get_spot(&wall, &tile, corner, rotation, size);
  struct zns_desktop_face face = {.width = size[0], .height = size[1]};
  glm_translate_make(face.corner, corner);
  glm_quat_rotate(face.corner, rotation, face.corner);
  float share = zns_desktop_find_share(shell, view, &face, 1.f);
  glm_vec3_lerp(wall.head, corner, share, corner);
  glm_vec2_scale(size, share, size);
  return share;
}

/** Moves and sizes it to fill its part of the wall, in front of what it
 * covers there. */
static void
zns_desktop_fill(struct zn_shell *shell, struct zns_view *view, bool glide)
{
  vec3 corner;
  versor rotation;
  vec2 size;
  float share = zns_desktop_get_spot(
      shell, view, view->snap.where, corner, rotation, size);
  zns_tiling_fill_spot(shell, view, corner, rotation, size, share, glide);
  view->snap.wall_pixel_per_meter =
      view->zn_view->floating.pixel_per_meter * share;
}

void
zns_desktop_snap(
    struct zn_shell *shell, struct zns_view *view, enum zns_snap where)
{
  struct zn_view *zn_view = view->zn_view;
  if (!zns_desktop_is_app(view) || !zn_view->floating.placed ||
      zn_view->floating.locked || zn_view->fullscreen.active)
    return;
  zns_overview_close(shell, NULL);

  if (where == ZNS_SNAP_NONE) {
    zns_desktop_restore(shell, view);
    return;
  }

  // carried there: it goes back to where it was picked up
  if (!view->held) zns_desktop_note_rest(shell, view);
  bool was_maximized = view->snap.where == ZNS_SNAP_MAXIMIZED;
  view->snap.where = ZNS_SNAP_NONE;  // (not counted as using the wall itself)
  // the wall stays under the outline shown on it
  if (shell->snap_ghost.where == ZNS_SNAP_NONE) zns_desktop_update_wall(shell);
  view->snap.where = where;
  view->untiled = true;  // out of the grid meanwhile

  bool maximized = where == ZNS_SNAP_MAXIMIZED;
  if (maximized != was_maximized)
    zn_view->impl->set_maximized(zn_view, maximized);
  zn_view_set_tiled(zn_view, !maximized);
  zns_desktop_fill(shell, view, true);
  zns_tiling_schedule(shell);
}

void
zns_desktop_adopt_maximized(struct zn_shell *shell, struct zns_view *view)
{
  struct zn_view *zn_view = view->zn_view;
  zn_view->maximize_status.maximized = false;  // (that is the monitor's)
  zns_desktop_snap(shell, view, ZNS_SNAP_MAXIMIZED);
  if (view->snap.where != ZNS_SNAP_MAXIMIZED) return;
  double width = zn_view->maximize_status.reset_box.width;
  double height = zn_view->maximize_status.reset_box.height;
  float was = view->snap.pixel_per_meter;
  float ppm = zns_view_get_density(width, height);
  vec3 inward = {(view->snap.width / was - width / ppm) / 2.f,
      (height / ppm - view->snap.height / was) / 2.f, 0};
  glm_quat_rotatev(view->snap.rotation, inward, inward);
  glm_vec3_add(view->snap.corner, inward, view->snap.corner);
  view->snap.pixel_per_meter = ppm;
  view->snap.width = width;
  view->snap.height = height;
}

void
zns_desktop_take_off(struct zns_view *view)
{
  if (view->snap.where == ZNS_SNAP_MAXIMIZED)
    view->zn_view->impl->set_maximized(view->zn_view, false);
  else if (view->snap.where != ZNS_SNAP_NONE)
    zn_view_set_tiled(view->zn_view, false);
  view->snap.where = ZNS_SNAP_NONE;
}

void
zns_desktop_pull_off(struct zns_view *view)
{
  struct zn_view *zn_view = view->zn_view;
  zns_desktop_take_off(view);
  view->shrunk = fmaxf(view->area.width / view->snap.width,
      view->area.height / view->snap.height);
  zn_view_set_floating_pose(zn_view, zn_view->floating.center,
      zn_view->floating.rotation, view->snap.pixel_per_meter * view->shrunk);
  zn_view->impl->set_size(zn_view, view->snap.width, view->snap.height);
}

// the quarters of the wall a window takes: top left 1, top right 2, bottom
// left 4, bottom right 8
static const uint8_t quarters[] = {
    [ZNS_SNAP_NONE] = 0,
    [ZNS_SNAP_LEFT] = 1 | 4,
    [ZNS_SNAP_RIGHT] = 2 | 8,
    [ZNS_SNAP_TOP] = 1 | 2,
    [ZNS_SNAP_BOTTOM] = 4 | 8,
    [ZNS_SNAP_TOP_LEFT] = 1,
    [ZNS_SNAP_TOP_RIGHT] = 2,
    [ZNS_SNAP_BOTTOM_LEFT] = 4,
    [ZNS_SNAP_BOTTOM_RIGHT] = 8,
    [ZNS_SNAP_MAXIMIZED] = 15,
};

uint32_t
zns_desktop_get_inner_edges(struct zns_view *view)
{
  switch (view->snap.where) {
    case ZNS_SNAP_LEFT:
      return WLR_EDGE_RIGHT;
    case ZNS_SNAP_RIGHT:
      return WLR_EDGE_LEFT;
    case ZNS_SNAP_TOP:
      return WLR_EDGE_BOTTOM;
    case ZNS_SNAP_BOTTOM:
      return WLR_EDGE_TOP;
    case ZNS_SNAP_TOP_LEFT:
      return WLR_EDGE_RIGHT | WLR_EDGE_BOTTOM;
    case ZNS_SNAP_TOP_RIGHT:
      return WLR_EDGE_LEFT | WLR_EDGE_BOTTOM;
    case ZNS_SNAP_BOTTOM_LEFT:
      return WLR_EDGE_RIGHT | WLR_EDGE_TOP;
    case ZNS_SNAP_BOTTOM_RIGHT:
      return WLR_EDGE_LEFT | WLR_EDGE_TOP;
    default:
      return 0;
  }
}

void
zns_desktop_get_wall_size(vec2 size)
{
  size[0] = WALL_WIDTH;
  size[1] = WALL_HEIGHT;
}

void
zns_desktop_divide_wall(struct zn_shell *shell, vec2 split)
{
  for (int i = 0; i < 2; i++)
    shell->desktop.split[i] = glm_clamp(split[i], SPLIT_LEAST, 1 - SPLIT_LEAST);
  struct zns_view *view;
  wl_list_for_each (view, &shell->view_list, link) {
    if (zns_desktop_get_inner_edges(view) != 0 &&
        !zn_view_is_absent(view->zn_view) && !view->zn_view->floating.locked)
      zns_desktop_fill(shell, view, false);
  }
}

int
zns_desktop_find_free(
    struct zn_shell *shell, struct zns_view *except, enum zns_snap free[4])
{
  uint8_t taken = 0;
  struct zns_view *view;
  wl_list_for_each (view, &shell->view_list, link) {
    if (view != except && !zn_view_is_absent(view->zn_view))
      taken |= quarters[view->snap.where];
  }
  int count = 0;
  if (taken == 0) return 0;  // no wall in use
  for (int where = ZNS_SNAP_LEFT; where <= ZNS_SNAP_BOTTOM_RIGHT; where++) {
    bool within = false;  // a bigger free part
    for (int i = 0; i < count; i++) {
      if ((quarters[free[i]] & quarters[where]) == quarters[where])
        within = true;
    }
    if ((quarters[where] & taken) == 0 && !within) free[count++] = where;
  }
  return count;
}

void
zns_desktop_offer_rest(struct zn_shell *shell, struct zns_view *view)
{
  enum zns_snap free[4];
  if (!shell->settings.tiling_popup || zns_desktop_get_inner_edges(view) == 0 ||
      zns_desktop_find_free(shell, NULL, free) != 1)
    return;
  zn_scene_set_focused_view(
      zn_server_get_singleton()->scene, view->zn_view);
  shell->overview.beside = free[0];
  zns_overview_open(shell, ZNS_OVERVIEW_BESIDE);
}

/* --- workspaces ----------------------------------------------------------- */

int
zns_desktop_workspace_count(struct zn_shell *shell)
{
  int last = 0;
  struct zns_view *view;
  if (!shell->settings.dynamic_workspaces) return shell->settings.workspaces;
  wl_list_for_each (view, &shell->view_list, link) {
    if (zns_desktop_is_everywhere(view)) continue;
    if (view->workspace > last) last = view->workspace;
    if (view->workspace + 1 > last) last = view->workspace + 1;
  }
  if (last < shell->desktop.current) last = shell->desktop.current;
  int count = last + 1;
  return count > ZNS_WORKSPACE_MAX ? ZNS_WORKSPACE_MAX : count;
}

/** Shows what belongs to the current workspace, hides the rest. */
static void
zns_desktop_apply_workspace(struct zn_shell *shell)
{
  struct zns_view *view;
  wl_list_for_each (view, &shell->view_list, link) {
    bool away = !zns_desktop_is_everywhere(view) &&
                view->workspace != shell->desktop.current;
    if (view->zn_view->floating.away == away) continue;
    if (away) view->zn_view->impl->close_popups(view->zn_view);
    view->zn_view->floating.away = away;
    zns_desktop_changed(view);
    if (!away) zns_home_play_appear(view);
  }
}

void
zns_desktop_tidy_workspaces(struct zn_shell *shell)
{
  struct zns_desktop *self = &shell->desktop;
  bool used[ZNS_WORKSPACE_MAX] = {false}, same = true;
  int to[ZNS_WORKSPACE_MAX], count = 0;
  struct zns_view *view;
  used[self->current] = true;
  wl_list_for_each (view, &shell->view_list, link) {
    if (!zns_desktop_is_everywhere(view)) used[view->workspace] = true;
  }
  for (int i = 0; i < ZNS_WORKSPACE_MAX; i++) {
    to[i] = i < shell->settings.workspaces ? i : shell->settings.workspaces - 1;
    if (shell->settings.dynamic_workspaces) to[i] = count;
    if (!used[i]) continue;
    count++;
    if (to[i] == i) continue;
    same = false;
    self->saved[to[i]] = self->saved[i];
  }
  if (same) return;

  wl_list_for_each (view, &shell->view_list, link)
    view->workspace = to[view->workspace];
  self->current = to[self->current];
  zns_desktop_apply_workspace(shell);
  zns_overview_refresh(shell);
  zns_tiling_schedule(shell);
}

void
zns_desktop_switch_workspace(struct zn_shell *shell, int workspace, bool focus)
{
  struct zns_desktop *self = &shell->desktop;
  int count = zns_desktop_workspace_count(shell);
  if (workspace < 0) workspace = 0;
  if (workspace >= count) workspace = count - 1;
  if (workspace == self->current) return;

  // the overview stays and shows what is there; its pickers don't
  bool browsing = shell->overview.mode == ZNS_OVERVIEW_BROWSE;
  if (!browsing) zns_overview_close(shell, NULL);
  // one stage, one film: it ends when its room is left
  if (shell->home.theatre && !zns_desktop_is_everywhere(shell->home.theatre))
    zns_home_set_theatre(&shell->home, shell->home.theatre, false);

  zns_tiling_save_shares(&shell->tiling, &self->saved[self->current]);
  self->current = workspace;
  zns_tiling_load_shares(&shell->tiling, &self->saved[workspace]);
  zns_desktop_apply_workspace(shell);
  if (focus) zns_desktop_focus_next(shell, NULL);
  if (browsing) zns_overview_open(shell, ZNS_OVERVIEW_BROWSE);  // (a film ended)
  zns_desktop_tidy_workspaces(shell);
  zns_overview_refresh(shell);
  zns_tiling_schedule(shell);
  zns_ray_grab_refresh();
  zn_info("Workspace %d of %d", self->current + 1,
      zns_desktop_workspace_count(shell));
}

void
zns_desktop_move_to_workspace(struct zn_shell *shell, struct zns_view *view,
    int workspace, bool follow)
{
  struct zn_server *server = zn_server_get_singleton();
  if (!zns_desktop_is_app(view)) return;
  struct zns_view *window = zns_view_get_root(view);
  int count = zns_desktop_workspace_count(shell);
  if (workspace < 0) workspace = 0;
  if (workspace >= count) workspace = count - 1;
  if (follow) zns_overview_close(shell, NULL);
  if (window->zn_view->fullscreen.active)
    zns_home_set_theatre(&shell->home, window, false);
  struct zns_view *each;
  wl_list_for_each (each, &shell->view_list, link) {
    if (zns_view_get_root(each) != window) continue;  // dialogs go along
    each->sticky = false;
    each->workspace = workspace;
  }
  if (follow) {
    zns_desktop_switch_workspace(shell, workspace, false);
    zns_desktop_apply_workspace(shell);
    zn_scene_set_focused_view(server->scene, view->zn_view);
  } else {
    zns_desktop_apply_workspace(shell);
    struct zn_view *focused = server->scene->focused_view;
    if (focused && focused->floating.away) zns_desktop_focus_next(shell, NULL);
    zns_desktop_tidy_workspaces(shell);
    zns_overview_refresh(shell);
  }
  zns_tiling_schedule(shell);
  zns_ray_grab_refresh();
}

void
zns_desktop_set_sticky(
    struct zn_shell *shell, struct zns_view *view, bool sticky)
{
  if (!zns_desktop_is_app(view) || view->sticky == sticky) return;
  struct zns_view *each, *window = zns_view_get_root(view);
  wl_list_for_each (each, &shell->view_list, link) {
    if (zns_view_get_root(each) != window) continue;
    each->sticky = sticky;
    each->workspace = shell->desktop.current;  // unstuck: it stays here
  }
  zns_desktop_apply_workspace(shell);
}

/* --- what the rest of Zen calls (zen/shell/shell.h) ------------------------ */

struct zns_view *
zns_desktop_find(struct zn_shell *shell, struct zn_view *zn_view)
{
  struct zns_view *view;
  wl_list_for_each (view, &shell->view_list, link) {
    if (view->zn_view == zn_view) return view;
  }
  return NULL;
}

void
zn_shell_reveal_view(struct zn_shell *shell, struct zn_view *zn_view)
{
  struct zns_view *view = zns_desktop_find(shell, zn_view);
  if (view == NULL) return;
  if (zn_view->floating.away)
    zns_desktop_switch_workspace(shell, view->workspace, false);
  if (zn_view->floating.minimized) zns_desktop_set_minimized(shell, view, false);
}

void
zn_shell_request_maximize(
    struct zn_shell *shell, struct zn_view *zn_view, bool maximized)
{
  struct zns_view *view = zns_desktop_find(shell, zn_view);
  if (view == NULL) return;
  if (maximized) {
    zns_desktop_snap(shell, view, ZNS_SNAP_MAXIMIZED);
  } else if (view->snap.where == ZNS_SNAP_MAXIMIZED) {
    zns_desktop_snap(shell, view, ZNS_SNAP_NONE);
  }
  zn_view->impl->schedule_configure(zn_view);  // it is owed an answer
}

bool
zn_shell_request_resize(
    struct zn_shell *shell, struct zn_view *zn_view, uint32_t edges)
{
  struct zn_server *server = zn_server_get_singleton();
  struct zns_view *view = zns_desktop_find(shell, zn_view);
  if (view == NULL || server->display_system != ZN_DISPLAY_SYSTEM_IMMERSIVE ||
      !zn_view->floating.placed)
    return false;
  zn_cursor_end_grab(server->scene->cursor);  // as in a move it asks for
  edges &= zn_view->floating.frame.movable;
  if (edges && !zn_view->floating.locked)
    zns_view_resize_ray_grab_start(server->scene->ray, view, edges);
  return true;
}

void
zn_shell_click_title(
    struct zn_shell *shell, struct zn_view *zn_view, uint32_t button)
{
  struct zns_view *view = zns_desktop_find(shell, zn_view);
  if (view) zns_frame_click_title(view, button);
}

void
zn_shell_request_minimize(struct zn_shell *shell, struct zn_view *zn_view)
{
  struct zns_view *view = zns_desktop_find(shell, zn_view);
  if (view) zns_desktop_set_minimized(shell, view, true);
}
