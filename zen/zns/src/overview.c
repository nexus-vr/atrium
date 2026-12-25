#include "zns/overview.h"

#include <cglm/quat.h>
#include <cglm/vec3.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <zen-common.h>

#include "zen/protocols/windows.h"
#include "zen/ray.h"
#include "zen/scene.h"
#include "zen/server.h"
#include "zns/app-info.h"
#include "zns/frame.h"
#include "zns/home.h"
#include "zns/shell.h"
#include "zns/tiling.h"
#include "zns/view.h"

// The grid: cells on an arc 1.3 m from the user, a little above the bar.
#define DISTANCE 1.3f
#define FIELD_WIDTH 1.9f    // meters along the arc
#define FIELD_HEIGHT 0.92f
#define LIFT 0.04f          // its middle, meters above eye level...
#define BROWSE_LIFT -0.02f  // ... with the workspaces above it
#define BAR_GAP 0.06f       // the bottom row's lowest edge above the bar
#define STRIP_GAP 0.05f     // the workspaces above the top row
#define CELL_WIDTH 0.62f    // smaller if there are many
#define CELL_HEIGHT 0.42f
#define COLUMNS_MAX 6
#define SIDE_ROOM 0.09f     // between pictures
#define TITLE_ROOM 0.038f   // under each, whatever its size
#define ROW_ROOM 0.045f     // under that
// beside a snapped window: smaller, and a little in front of the wall
#define BESIDE_SCALE 0.8f
#define BESIDE_MARGIN 0.12f
#define BESIDE_NEARER 0.05f
// the chosen one: a little bigger and nearer
#define CHOSEN_SCALE 1.14f
#define CHOSEN_NEARER 0.09f
// an app's other windows look out behind the front one
#define STACK_UP 0.018f
#define STACK_BACK 0.03f
#define STACK_SCALE 0.94f
#define STACK_SHOWN 2
#define OPEN_MS 260
#define STEP_MS 140
#define CLOSE_MS 240
// a picked window resting further round than this comes in front instead
#define IN_VIEW_ANGLE (55.f * GLM_PIf / 180.f)
#define RAY_AT_REST (2.5f * GLM_PIf / 180.f)

/* --- which windows -------------------------------------------------------- */

static bool
zns_overview_is_put_away(struct zns_view *view)
{
  return view->zn_view->floating.minimized ||
         (view->overview.in && view->overview.was_minimized);
}

/** App windows take part, their dialogs along with them; Atrium's own panels
 * and orbs stay where they are. */
static bool
zns_overview_takes_part(struct zn_shell *shell, struct zns_view *view,
    enum zns_overview_mode mode, const char *app)
{
  if (!zns_desktop_is_app(view) || zns_view_get_parent(view) != NULL ||
      !view->zn_view->floating.placed || view->zn_view->floating.concealed)
    return false;
  bool here = view->sticky || view->workspace == shell->desktop.current;
  switch (mode) {
    case ZNS_OVERVIEW_BROWSE:
      return here && !zns_overview_is_put_away(view);
    case ZNS_OVERVIEW_WINDOWS:
      return here || !shell->settings.windows_from_here;
    case ZNS_OVERVIEW_APPS:
      return here || !shell->settings.apps_from_here;
    case ZNS_OVERVIEW_GROUP:
      return (here || !shell->settings.apps_from_here) &&
             strcmp(zns_view_get_app_id(view), app) == 0;
    case ZNS_OVERVIEW_BESIDE:
      return (here || shell->settings.tiling_from_all) &&
             view->snap.where == ZNS_SNAP_NONE &&
             !view->zn_view->floating.locked && zns_frame_can_maximize(view);
    case ZNS_OVERVIEW_CLOSED:
      break;
  }
  return false;
}

static bool
zns_overview_comes_before(struct zns_view *view, struct zns_view *other)
{
  bool away = zns_overview_is_put_away(view);
  if (away != zns_overview_is_put_away(other)) return !away;
  return view->focused_at > other->focused_at;
}

static int
zns_overview_collect_without(struct zn_shell *shell,
    enum zns_overview_mode mode, struct zns_view *except,
    struct zns_view *views[ZNS_OVERVIEW_MAX])
{
  struct zns_view *view, *latest = NULL;
  wl_list_for_each (view, &shell->view_list, link) {  // the app in use
    if (view != except && zns_desktop_is_app(view) &&
        (!latest || view->focused_at > latest->focused_at))
      latest = view;
  }
  const char *app = latest ? zns_view_get_app_id(latest) : "";
  int count = 0;
  wl_list_for_each (view, &shell->view_list, link) {
    if (view == except || !zns_overview_takes_part(shell, view, mode, app))
      continue;
    int at = count < ZNS_OVERVIEW_MAX ? count++ : ZNS_OVERVIEW_MAX;
    for (; at > 0 && zns_overview_comes_before(view, views[at - 1]); at--) {
      if (at < ZNS_OVERVIEW_MAX) views[at] = views[at - 1];
    }
    if (at < ZNS_OVERVIEW_MAX) views[at] = view;
  }
  return count;
}

int
zns_overview_collect(struct zn_shell *shell, enum zns_overview_mode mode,
    struct zns_view *views[ZNS_OVERVIEW_MAX])
{
  return zns_overview_collect_without(shell, mode, NULL, views);
}

/** A cell for each window; or one for each app, its windows one after the
 * other in `views`. */
static void
zns_overview_assign(struct zns_overview *self, struct zns_view **views)
{
  bool stacks = self->mode == ZNS_OVERVIEW_APPS;
  int count = 0;
  self->cells = 0;
  for (int i = 0; i < self->count; i++) {
    if (views[i] == NULL) continue;
    const char *app = zns_view_get_app_id(views[i]);
    int depth = 0;
    for (int j = i; j < self->count; j++) {
      struct zns_view *view = views[j];
      if (view == NULL ||
          (j > i && (!stacks || strcmp(zns_view_get_app_id(view), app) != 0)))
        continue;
      view->overview.cell = self->cells;
      view->overview.depth = depth++;
      self->views[count++] = view;
      views[j] = NULL;
    }
    self->cells++;
  }
}

/* --- the grid ------------------------------------------------------------- */

static void
zns_overview_init_field(struct zn_shell *shell)
{
  struct zns_overview *self = &shell->overview;
  struct zns_overview_field *field = &self->field;
  zns_home_get_viewer(field->head, field->forward);
  field->distance = DISTANCE;
  field->middle =
      field->head[1] + (self->mode == ZNS_OVERVIEW_BROWSE ? BROWSE_LIFT : LIFT);
  field->width = FIELD_WIDTH;
  field->height = FIELD_HEIGHT;
  if (self->mode != ZNS_OVERVIEW_BESIDE) return;

  vec3 corner, center;
  versor rotation;
  vec2 size;
  zns_desktop_get_spot(
      shell, self->views[0], self->beside, corner, rotation, size);
  glm_quat_rotatev(
      rotation, (vec3){size[0] / 2.f, -size[1] / 2.f, 0}, center);
  glm_vec3_add(corner, center, center);
  glm_vec3_copy(shell->desktop.wall_head, field->head);
  glm_vec3_sub(center, field->head, field->forward);
  field->forward[1] = 0;
  field->distance = glm_vec3_norm(field->forward) - BESIDE_NEARER;
  glm_vec3_normalize(field->forward);
  field->middle = center[1];
  field->width = size[0] - BESIDE_MARGIN;
  field->height = size[1] - BESIDE_MARGIN;
}

/** The columns that show the pictures biggest (almost: without a gap in the
 * last row, or else side by side, is better); how big. */
static float
zns_overview_choose_columns(struct zns_overview *self)
{
  const struct zns_overview_field *field = &self->field;
  float most = self->mode == ZNS_OVERVIEW_BESIDE ? BESIDE_SCALE : 1.f;
  float best = 0;
  int least_empty = 0;
  self->columns = 1;
  for (int columns = 1; columns <= COLUMNS_MAX && columns <= self->cells;
       columns++) {
    int rows = (self->cells + columns - 1) / columns;
    int empty = columns * rows - self->cells;
    float scale = fminf(most, fminf(field->width / (columns * CELL_WIDTH),
                                  field->height / (rows * CELL_HEIGHT)));
    if (scale < best * 0.95f || (scale < best * 1.05f && empty > least_empty))
      continue;
    best = scale;
    least_empty = empty;
    self->columns = columns;
  }
  return self->cells > 0 ? best : most;
}

/** Its pixels per meter in a cell, shrunk to fit; never bigger than it is. */
static float
zns_overview_fit(struct zns_view *view, float scale, bool chosen)
{
  struct wlr_fbox fbox;
  zn_view_get_surface_fbox(view->zn_view, &fbox);
  float ppm = fmaxf(fbox.width / ((CELL_WIDTH - SIDE_ROOM) * scale),
      fbox.height / ((CELL_HEIGHT - ROW_ROOM) * scale - TITLE_ROOM));
  ppm = fmaxf(ppm, view->overview.pixel_per_meter);
  return chosen ? ppm / CHOSEN_SCALE : ppm;
}

/** Each picture glides (and shrinks) to its cell. */
static void
zns_overview_place(struct zn_shell *shell, uint32_t duration_ms)
{
  struct zns_overview *self = &shell->overview;
  const struct zns_overview_field *field = &self->field;
  vec3 head, forward;
  glm_vec3_copy((float *)field->head, head);
  glm_vec3_copy((float *)field->forward, forward);
  vec3 right = {-forward[2], 0, forward[0]};
  float scale = zns_overview_choose_columns(self);
  float cell_width = CELL_WIDTH * scale, cell_height = CELL_HEIGHT * scale;
  int rows = (self->cells + self->columns - 1) / self->columns;

  // the top edge: clear of the bar, whether that is low or high
  bool strip = self->mode == ZNS_OVERVIEW_BROWSE;
  float top = field->middle + rows * cell_height / 2.f;
  float above, below;
  if (self->mode != ZNS_OVERVIEW_BESIDE &&
      zns_view_bar_limits(head, &above, &below)) {
    if (isfinite(above))
      top = fmaxf(top, head[1] + field->distance * tanf(above) + BAR_GAP +
                           rows * cell_height);
    if (isfinite(below))
      top = fminf(top, head[1] + field->distance * tanf(below) - BAR_GAP -
                           (strip ? STRIP_GAP + ZNS_STRIP_HEIGHT : 0));
  }

  float front_ppm = 1, front_top = 0, front_width = 0, front_height = 0;
  for (int i = 0; i < self->count; i++) {
    struct zns_view *view = self->views[i];
    int cell = view->overview.cell;
    int row = cell / self->columns, column = cell % self->columns;
    int in_row =
        row == rows - 1 ? self->cells - row * self->columns : self->columns;
    int behind = view->overview.depth < STACK_SHOWN ? view->overview.depth
                                                    : STACK_SHOWN;
    float angle =
        (column - (in_row - 1) / 2.f) * cell_width / field->distance;
    vec3 direction, center;
    glm_vec3_scale(forward, cosf(angle), direction);
    glm_vec3_muladds(right, sinf(angle), direction);
    bool chosen = cell == self->selected;
    float ppm = zns_overview_fit(view, scale, chosen);

    struct wlr_fbox fbox;
    zn_view_get_surface_fbox(view->zn_view, &fbox);
    center[1] = top - (row + 0.5f) * cell_height + TITLE_ROOM / 2.f;
    if (behind == 0) {
      front_ppm = ppm;
      front_width = fbox.width / ppm;
      front_height = fbox.height / ppm;
      front_top = center[1] + front_height / 2.f;
    } else {  // no bigger than the front one, its top edge above that one's
      float fits = fmaxf(fbox.width / front_width, fbox.height / front_height);
      ppm = fmaxf(fmaxf(ppm, front_ppm), fits) / powf(STACK_SCALE, behind);
      center[1] = front_top + behind * STACK_UP - fbox.height / ppm / 2.f;
    }
    float distance = field->distance - (chosen ? CHOSEN_NEARER : 0) +
                     behind * STACK_BACK;
    center[0] = head[0] + direction[0] * distance;
    center[2] = head[2] + direction[2] * distance;
    versor rotation;
    glm_quatv(rotation, atan2f(-direction[0], -direction[2]), (vec3){0, 1, 0});

    if (!view->held)
      zns_home_animate_pose(
          &shell->home, view, center, rotation, ppm, duration_ms);
    zns_frame_update(view);
  }
  if (strip) zns_strip_show(shell, field, top + STRIP_GAP);
}

void
zns_overview_lay_out(struct zn_shell *shell)
{
  if (zns_overview_is_open(shell)) zns_overview_place(shell, STEP_MS);
}

/* --- in and out ----------------------------------------------------------- */

static void
zns_overview_take(struct zns_view *view)
{
  struct zn_view *zn_view = view->zn_view;
  zn_view->impl->close_popups(zn_view);
  zns_home_get_rest(view, view->overview.center, view->overview.rotation,
      &view->overview.pixel_per_meter);
  view->overview.was_lifted = view->lift.on;
  zns_home_release_view(view);
  view->overview.in = true;
  view->overview.was_minimized = zn_view->floating.minimized;
  view->overview.was_away = zn_view->floating.away;
  if (zn_view_is_absent(zn_view)) {  // shown for as long as this is open
    zn_view->floating.minimized = zn_view->floating.away = false;
    zns_home_play_appear(view);
  }
}

/** Back to where it rests, and out of sight again unless it was picked. */
static void
zns_overview_put_back(
    struct zn_shell *shell, struct zns_view *view, bool picked)
{
  struct zn_view *zn_view = view->zn_view;
  struct zns_view *dialog;
  view->overview.in = false;
  view->comes_up = picked || view->overview.was_lifted;
  zns_home_animate_pose(&shell->home, view, view->overview.center,
      view->overview.rotation, view->overview.pixel_per_meter, CLOSE_MS);
  if (picked) {
    wl_list_for_each (dialog, &shell->view_list, link) {
      if (view->overview.was_minimized && zns_view_is_dialog_of(dialog, view))
        zns_desktop_set_minimized(shell, dialog, false);
    }
  } else if (view->overview.was_minimized || view->overview.was_away) {
    zn_view->floating.minimized |= view->overview.was_minimized;
    zn_view->floating.away |= view->overview.was_away;
    zn_view->appearance_damage |= ZNA_VIEW_DAMAGE_GEOMETRY;
    zn_view_commit_appearance(zn_view);
  }
  zns_frame_update(view);
}

/** To its workspace, and it comes round if it is out of view. */
static void
zns_overview_reveal(struct zn_shell *shell, struct zns_view *pick)
{
  if (pick->overview.was_away)
    zns_desktop_switch_workspace(shell, pick->workspace, false);

  vec3 head, forward, to;
  zns_home_get_viewer(head, forward);
  glm_vec3_sub(pick->overview.center, head, to);
  to[1] = 0;
  if (glm_vec3_norm(to) < 0.05f ||
      glm_vec3_angle(to, forward) < IN_VIEW_ANGLE ||
      pick->zn_view->floating.locked)
    return;
  // behind or beside the user: bring it round, at its own size
  zns_home_release_view(pick);
  zn_view_set_floating_pose(pick->zn_view, pick->zn_view->floating.center,
      pick->zn_view->floating.rotation, pick->overview.pixel_per_meter);
  zns_view_place_in_front(pick);
}

static struct zns_view *
zns_overview_find_focused(struct zn_shell *shell)
{
  struct zn_view *focused = zn_server_get_singleton()->scene->focused_view;
  struct zns_view *view;
  wl_list_for_each (view, &shell->view_list, link) {
    if (view->zn_view == focused) return view;
  }
  return NULL;
}

void
zns_overview_open(struct zn_shell *shell, enum zns_overview_mode mode)
{
  struct zns_overview *self = &shell->overview;
  struct zn_server *server = zn_server_get_singleton();
  if (self->mode != ZNS_OVERVIEW_CLOSED || server->screen_locked) return;
  zns_arrows_end(shell, true);
  struct zns_view *view, *views[ZNS_OVERVIEW_MAX];
  wl_list_for_each (view, &shell->view_list, link) {
    if (view->held) return;  // in the hand
  }
  zns_desktop_note_used(shell);
  self->count = zns_overview_collect(shell, mode, views);
  if (self->count == 0 && mode != ZNS_OVERVIEW_BROWSE) return;

  // the launcher makes room; windows it had moved back come from there
  if (shell->home.view) {
    struct zn_view *launcher = shell->home.view->zn_view;
    launcher->impl->close(launcher);
  }
  self->mode = mode;
  self->selected = 0;
  self->stepped = false;
  zns_overview_assign(self, views);
  for (int i = 0; i < self->count; i++) zns_overview_take(self->views[i]);
  zns_overview_init_field(shell);

  self->was_focused = zns_overview_find_focused(shell);
  if (self->was_focused &&
      (self->was_focused->is_bar || self->was_focused->is_launcher))
    self->was_focused = NULL;
  if (mode != ZNS_OVERVIEW_BESIDE)
    zn_scene_set_focused_view(server->scene, NULL);
  else
    zns_snap_ghost_show(shell, self->views[0], self->beside);
  zns_switcher_handle_open(shell);
  self->ray_moved = false;
  glm_vec3_copy(server->scene->ray->direction, self->ray_was);

  zns_overview_place(shell, OPEN_MS);
  zn_info("Overview open (%d windows)", self->count);
}

static void
zns_overview_end(struct zn_shell *shell, struct zns_view *pick)
{
  struct zns_overview *self = &shell->overview;
  struct zn_server *server = zn_server_get_singleton();
  enum zns_overview_mode mode = self->mode;
  struct zns_view *views[ZNS_OVERVIEW_MAX];
  int count = self->count;
  memcpy(views, self->views, sizeof views);
  self->mode = ZNS_OVERVIEW_CLOSED;
  self->count = self->cells = 0;
  for (int i = 0; i < count; i++)
    zns_overview_put_back(shell, views[i], views[i] == pick);
  zns_strip_hide(shell);
  if (mode == ZNS_OVERVIEW_BESIDE)
    zns_snap_ghost_show(shell, NULL, ZNS_SNAP_NONE);
  zns_home_restage(&shell->home, pick);
  if (pick && mode == ZNS_OVERVIEW_BESIDE) {
    if (pick->overview.was_away)
      zns_desktop_move_to_workspace(shell, pick, shell->desktop.current, false);
    zns_desktop_snap(shell, pick, self->beside);
  } else if (pick) {
    zns_overview_reveal(shell, pick);
  }

  // the keyboard: to the one picked; else to a box that opened meanwhile, or
  // back to the window that had it
  zns_switcher_handle_closed(shell);
  struct zns_view *focused = zns_overview_find_focused(shell);
  struct zns_view *back = self->was_focused;
  self->was_focused = NULL;
  if (pick) {
    if (focused == NULL || !zns_view_is_dialog_of(focused, pick))
      zn_scene_set_focused_view(server->scene, pick->zn_view);
  } else if (!shell->switcher.searching &&
             (focused == NULL || focused->is_bar)) {
    bool there = back && !zn_view_is_absent(back->zn_view);
    zn_scene_set_focused_view(server->scene, there ? back->zn_view : NULL);
    zns_desktop_schedule_focus_next(shell);  // not now: one may be going away
  }
  zns_tiling_schedule(shell);
  zn_info("Overview closed%s", pick ? " (a window picked)" : "");
}

void
zns_overview_close(struct zn_shell *shell, struct zns_view *pick)
{
  if (!zns_overview_is_open(shell)) return;
  zns_overview_end(shell, pick);
  zns_desktop_note_used(shell);
  zns_desktop_restack(shell, true);
}

bool
zns_overview_is_open(struct zn_shell *shell)
{
  return shell->overview.mode != ZNS_OVERVIEW_CLOSED;
}

bool
zns_overview_has(struct zns_view *view)
{
  return zns_view_get_root(view)->overview.in;
}

/* --- choosing ------------------------------------------------------------- */

struct zns_view *
zns_overview_get_chosen(struct zn_shell *shell)
{
  struct zns_overview *self = &shell->overview;
  for (int i = 0; i < self->count; i++) {
    if (self->views[i]->overview.cell == self->selected) return self->views[i];
  }
  return NULL;
}

/** A key chose: the ray has to move before it chooses again. */
static void
zns_overview_rest_ray(struct zns_overview *self)
{
  self->ray_moved = false;
  glm_vec3_copy(
      zn_server_get_singleton()->scene->ray->direction, self->ray_was);
}

void
zns_overview_step(struct zn_shell *shell, int x, int y)
{
  struct zns_overview *self = &shell->overview;
  if (self->cells == 0) return;
  if (y != 0 && self->mode == ZNS_OVERVIEW_APPS) {
    zns_overview_step_within(shell, y);
    return;
  }
  zns_overview_rest_ray(self);
  int to = self->selected + x;
  if (x != 0) to = (to % self->cells + self->cells) % self->cells;
  int last_row = (self->cells - 1) / self->columns;
  if (y != 0) {
    to += y * self->columns;
    if (to >= self->cells && self->selected / self->columns < last_row)
      to = self->cells - 1;
  }
  if (to < 0 || to >= self->cells) return;
  self->selected = to;
  self->stepped = false;
  zns_overview_place(shell, STEP_MS);
}

void
zns_overview_step_within(struct zn_shell *shell, int step)
{
  struct zns_overview *self = &shell->overview;
  int first = 0, count = 0;
  for (int i = 0; i < self->count; i++) {
    if (self->views[i]->overview.cell < self->selected) first++;
    if (self->views[i]->overview.cell == self->selected) count++;
  }
  if (count == 0) return;
  zns_overview_rest_ray(self);
  self->stepped = true;
  struct zns_view *was[ZNS_OVERVIEW_MAX];
  memcpy(was, self->views + first, count * sizeof was[0]);
  for (int i = 0; i < count; i++) {
    self->views[first + i] = was[(i + step + count) % count];
    self->views[first + i]->overview.depth = i;
  }
  zns_overview_place(shell, STEP_MS);
}

void
zns_overview_point(struct zn_shell *shell, struct zns_view *view)
{
  struct zns_overview *self = &shell->overview;
  struct zn_ray *ray = zn_server_get_singleton()->scene->ray;
  view = zns_view_get_root(view);
  if (!view->overview.in) return;
  if (!self->ray_moved &&
      glm_vec3_angle(ray->direction, self->ray_was) < RAY_AT_REST)
    return;
  self->ray_moved = true;
  if (view->overview.cell == self->selected) return;
  self->selected = view->overview.cell;
  self->stepped = false;
  zns_overview_place(shell, STEP_MS);
}

bool
zns_overview_pick(struct zn_shell *shell, struct zns_view *view)
{
  struct zns_overview *self = &shell->overview;
  view = zns_view_get_root(view);
  if (self->mode == ZNS_OVERVIEW_CLOSED || !view->overview.in) return false;
  for (int i = 0; i < self->count; i++) {  // the front one of its stack
    if (self->views[i]->overview.cell != view->overview.cell) continue;
    view = self->views[i];
    break;
  }
  zns_overview_close(shell, view);
  return true;
}

void
zns_overview_make_way(struct zn_shell *shell, struct zns_view *view)
{
  if (shell->overview.mode == ZNS_OVERVIEW_BESIDE ||
      !zns_overview_pick(shell, view))
    zns_overview_close(shell, NULL);
}

/* --- windows come and go -------------------------------------------------- */

static void
zns_overview_update(struct zn_shell *shell, struct zns_view *gone)
{
  struct zns_overview *self = &shell->overview;
  if (self->mode == ZNS_OVERVIEW_CLOSED) return;
  struct zns_view *chosen = zns_overview_get_chosen(shell);
  struct zns_view *views[ZNS_OVERVIEW_MAX], *before[ZNS_OVERVIEW_MAX];
  int was_count = self->count;
  memcpy(before, self->views, sizeof before);
  if (self->was_focused && (self->was_focused == gone ||
                               zn_view_is_absent(self->was_focused->zn_view)))
    self->was_focused = NULL;
  bool beside_none =
      self->mode == ZNS_OVERVIEW_BESIDE && self->was_focused == NULL;
  self->count = zns_overview_collect_without(shell, self->mode, gone, views);
  if (beside_none ||
      (self->count == 0 && self->mode != ZNS_OVERVIEW_BROWSE)) {
    self->count = 0;
    for (int i = 0; i < was_count; i++) {
      if (before[i] != gone) self->views[self->count++] = before[i];
    }
    zns_overview_end(shell, NULL);
    return;
  }
  for (int i = 0; i < was_count; i++) {
    bool stays = before[i] == gone;
    for (int j = 0; j < self->count; j++) stays |= views[j] == before[i];
    if (!stays) zns_overview_put_back(shell, before[i], false);
  }
  for (int i = 0; i < self->count; i++) {
    if (!views[i]->overview.in) zns_overview_take(views[i]);
  }
  zns_overview_assign(self, views);
  for (int i = 0; chosen && i < self->count; i++) {
    if (self->views[i] == chosen) self->selected = chosen->overview.cell;
  }
  if (self->selected >= self->cells) self->selected = self->cells - 1;
  if (self->selected < 0) self->selected = 0;
  zns_overview_place(shell, STEP_MS);
}

void
zns_overview_refresh(struct zn_shell *shell)
{
  zns_overview_update(shell, NULL);
}

void
zns_overview_handle_new_view(struct zn_shell *shell, struct zns_view *view)
{
  struct zns_overview *self = &shell->overview;
  struct zns_view *window = zns_view_get_root(view);
  if (self->mode == ZNS_OVERVIEW_CLOSED) return;
  if (window != view && window->overview.in) {
    zns_overview_close(shell, window);  // it asks something: "Save changes?"
  } else if (!zns_desktop_is_app(view)) {
    if (zn_shell_focuses_new_view(view->zn_view))
      zns_overview_close(shell, NULL);  // so does Atrium
  } else if (self->mode == ZNS_OVERVIEW_BESIDE) {
    zns_overview_close(shell, NULL);
  } else {
    zns_overview_update(shell, NULL);
  }
}

void
zns_overview_forget(struct zn_shell *shell, struct zns_view *view)
{
  if (view->overview.in || view == shell->overview.was_focused)
    zns_overview_update(shell, view);
}

void
zns_overview_get_frame(struct zns_view *view, struct zn_view_frame *frame)
{
  struct zn_shell *shell = zn_server_get_singleton()->shell;
  struct zns_overview *self = &shell->overview;
  frame->picture = true;
  if (!view->overview.in || view->overview.depth > 0) return;

  const struct zns_app_info *app = zns_app_info_get(zns_view_get_app_id(view));
  const char *title = view->zn_view->impl->get_title
                          ? view->zn_view->impl->get_title(view->zn_view)
                          : NULL;
  frame->chosen = view->overview.cell == self->selected;
  bool named = self->mode == ZNS_OVERVIEW_APPS &&
               !(frame->chosen && self->stepped);
  if (app->name && (named || title == NULL || title[0] == '\0'))
    title = app->name;
  snprintf(frame->title, sizeof frame->title, "%s", title ? title : "");
  frame->icon = app->icon;
  if (view->hover_part != ZNS_VIEW_PART_NONE && !view->held &&
      self->mode != ZNS_OVERVIEW_BESIDE)
    frame->buttons[0] = ZN_VIEW_BUTTON_CLOSE;
}
