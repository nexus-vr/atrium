#include "zns/tiling.h"

#include <cglm/quat.h>
#include <cglm/vec3.h>
#include <math.h>
#include <string.h>
#include <wlr/util/edges.h>
#include <zen-common.h>

#include "zen/scene.h"
#include "zen/server.h"
#include "zen/xr-input.h"
#include "zns/home.h"
#include "zns/shell.h"
#include "zns/view.h"

#define TILE_RADIUS 1.5f        // meters from the user to the wall
#define TILE_HEIGHT 0.85f       // meters: stays clear of the top bar
#define TILE_DROP 0.05f         // the wall's middle sits just below the eyes
#define TILE_GAP 0.03f          // meters between windows
#define TILE_PIXEL_PER_METER 1100.f
#define TILE_WIDTH_PER_WINDOW 0.95f  // the wall widens by this per window...
#define TILE_MIN_WIDTH 2.8f          // ...from this (about 107 degrees)
#define TILE_MAX_WIDTH 4.4f          // ...up to this (about 168 degrees)
#define TILE_ASPECT 1.6f        // the shape a window's share aims for
#define TILE_MIN_SIDE 0.3f      // meters a window keeps when a neighbour grows
#define TILE_GLIDE_MS 280

typedef struct zns_tile tile_t;

static bool
zns_tiling_takes_part(struct zns_view *view)
{
  // agent panels (docked on the bar or not) are never in the grid: an
  // undocked one stays where the user put it
  return !view->is_bar && !view->is_launcher &&
         !zns_home_is_assistant(view->zn_view) && !zns_view_is_dialog(view) &&
         !view->untiled && view->zn_view->floating.placed &&
         !view->zn_view->floating.locked &&
         !view->zn_view->fullscreen.active &&  // a theatre screen stays put
         !view->overview.in &&  // in the overview: it comes back after
         !zns_lock_is_panel(view->zn_view) && !zn_view_is_absent(view->zn_view);
}

/** The windows in the grid, oldest first (the first keeps the first tile). */
static int
zns_tiling_collect(struct zn_shell *shell, struct zns_view **views)
{
  int count = 0;
  struct zns_view *view;
  wl_list_for_each_reverse (view, &shell->view_list, link) {
    if (!zns_tiling_takes_part(view)) continue;
    if (count == ZNS_TILE_MAX) break;
    views[count++] = view;
  }
  return count;
}

static void zns_tiling_layout(struct zns_tiling *self, const float *ratio,
    tile_t *tiles, tile_t *spaces);

/** count windows with these shares of the wall (summing to 1), each split
 * the better-shaped way. */
static void
zns_tiling_set_shares(struct zns_tiling *self, int count, const float *shares)
{
  self->count = count;
  self->width = count * TILE_WIDTH_PER_WINDOW;
  if (self->width < TILE_MIN_WIDTH) self->width = TILE_MIN_WIDTH;
  if (self->width > TILE_MAX_WIDTH) self->width = TILE_MAX_WIDTH;

  float w = self->width, h = TILE_HEIGHT, left = 1.f;
  for (int i = 0; i < count - 1; i++) {
    // this window's part of the space still left
    float share = left > 1e-4f ? shares[i] / left : 1.f / (count - i);
    if (!(share > 0.05f)) share = 0.05f;
    if (share > 0.95f) share = 0.95f;
    left -= shares[i];
    float side_by_side = fabsf(logf((w * share / h) / TILE_ASPECT));
    float one_above = fabsf(logf((w / (h * share)) / TILE_ASPECT));
    self->ratio[i] = share;
    self->across[i] = one_above < side_by_side;
    if (self->across[i])
      h *= 1.f - share;
    else
      w *= 1.f - share;
  }
}

/** Equal shares for count windows. */
static void
zns_tiling_set_defaults(struct zns_tiling *self, int count)
{
  float shares[ZNS_TILE_MAX];
  for (int i = 0; i < count; i++) shares[i] = 1.f / count;
  zns_tiling_set_shares(self, count, shares);
}

/**
 * The windows in the grid are now views[0..count): if they changed, those
 * still there keep their part of the wall (in proportion), newcomers get
 * 1/count each.
 */
static void
zns_tiling_sync(struct zns_tiling *self, struct zns_view **views, int count)
{
  bool same = count == self->count;
  for (int i = 0; same && i < count; i++) same = views[i] == self->members[i];
  if (same) return;

  float shares[ZNS_TILE_MAX];
  float kept = 0;
  int known = 0;
  if (self->count > 0) {
    tile_t old[ZNS_TILE_MAX];
    zns_tiling_layout(self, self->ratio, old, NULL);
    float total = self->width * TILE_HEIGHT;
    for (int i = 0; i < count; i++) {
      shares[i] = -1;
      for (int j = 0; j < self->count; j++) {
        if (self->members[j] != views[i] || self->members[j] == NULL) continue;
        shares[i] = old[j].w * old[j].h / total;
        kept += shares[i];
        known++;
        break;
      }
    }
  }
  if (known == 0 || !(kept > 1e-4f)) {
    zns_tiling_set_defaults(self, count);
  } else {
    int fresh = count - known;
    float fresh_share = 1.f / count;
    float scale = (1.f - fresh * fresh_share) / kept;
    for (int i = 0; i < count; i++)
      shares[i] = shares[i] < 0 ? fresh_share : shares[i] * scale;
    zns_tiling_set_shares(self, count, shares);
  }
  for (int i = 0; i < ZNS_TILE_MAX; i++) self->members[i] = i < count ? views[i] : NULL;
}

/** The tiles (and the space each split divided) for the given shares. */
static void
zns_tiling_layout(struct zns_tiling *self, const float *ratio, tile_t *tiles,
    tile_t *spaces)
{
  tile_t space = {0, 0, self->width, TILE_HEIGHT};
  for (int i = 0; i < self->count; i++) {
    if (spaces) spaces[i] = space;
    if (i == self->count - 1) {
      tiles[i] = space;
      break;
    }
    tile_t first = space, rest = space;
    if (self->across[i]) {  // one above the other
      first.h = space.h * ratio[i];
      rest.y = space.y + first.h;
      rest.h = space.h - first.h;
    } else {  // side by side
      first.w = space.w * ratio[i];
      rest.x = space.x + first.w;
      rest.w = space.w - first.w;
    }
    tiles[i] = first;
    space = rest;
  }
}

#define TILE_CHROME_BELOW 0.045f  // meters of controls under the lowest windows

/** How far the wall rises so its lowest windows (their controls too) sit
 * above the bar as the user sees it, never down by the floor. */
static float
zns_tiling_lift(const struct zns_tiling_wall *wall)
{
  float above, below;
  vec3 head = {wall->head[0], wall->head[1], wall->head[2]};
  if (!zns_view_bar_limits(head, &above, &below) || !isfinite(above)) {
    return 0;
  }
  float bottom = -TILE_DROP - wall->height / 2.f - TILE_CHROME_BELOW;
  float lowest = TILE_RADIUS * tanf(above);
  return lowest > bottom ? lowest - bottom : 0;
}

void
zns_tiling_get_spot(const struct zns_tiling_wall *wall,
    const struct zns_tile *t, vec3 corner, versor rotation, vec2 size)
{
  size[0] = t->w - TILE_GAP;  // the window's own area, inside the gaps
  size[1] = t->h - TILE_GAP;
  float mid_x = t->x + t->w / 2.f - wall->width / 2.f;  // from the wall's middle
  float mid_y = t->y + t->h / 2.f - wall->height / 2.f;

  vec3 forward = {wall->forward[0], wall->forward[1], wall->forward[2]};
  vec3 head = {wall->head[0], wall->head[1], wall->head[2]};
  vec3 right = {-forward[2], 0, forward[0]};
  float angle = mid_x / TILE_RADIUS;
  vec3 direction;
  glm_vec3_scale(forward, cosf(angle), direction);
  glm_vec3_muladds(right, sinf(angle), direction);

  vec3 center;
  glm_vec3_scale(direction, TILE_RADIUS, center);
  glm_vec3_add(head, center, center);
  center[1] += -TILE_DROP + zns_tiling_lift(wall) - mid_y;

  glm_quatv(rotation, atan2f(-direction[0], -direction[2]), (vec3){0, 1, 0});

  vec3 half = {-size[0] / 2.f, size[1] / 2.f, 0};
  glm_quat_rotatev(rotation, half, half);
  glm_vec3_add(center, half, corner);
}

void
zns_tiling_fill_spot(struct zn_shell *shell, struct zns_view *view,
    vec3 corner, versor rotation, vec2 size, float share, bool glide)
{
  struct zn_view *zn_view = view->zn_view;
  float ppm = TILE_PIXEL_PER_METER / share;
  float w = size[0], h = size[1];

  // An app that can't get as small as its tile (Calculator, say) is drawn
  // finer instead, so it still fits the tile rather than spilling over.
  uint32_t min_w = 0, min_h = 0;
  if (zn_view->impl->get_min_size)
    zn_view->impl->get_min_size(zn_view, &min_w, &min_h);
  if (min_w > w * ppm) ppm = min_w / w;
  if (min_h > h * ppm) ppm = min_h / h;

  if (ppm != zn_view->floating.pixel_per_meter) {
    zn_view_set_floating_pose(
        zn_view, zn_view->floating.center, zn_view->floating.rotation, ppm);
  }
  zns_home_release_view(view);
  view->shrunk = 1;

  // Zen keeps a window's top-left corner still when its size changes, so
  // the window goes by its corner: where the tile's corner is.
  vec3 offset, now_corner, center;
  zns_view_get_corner(view, offset);
  glm_quat_rotatev(zn_view->floating.rotation, offset, now_corner);
  glm_vec3_add(zn_view->floating.center, now_corner, now_corner);
  bool far = glm_vec3_distance(now_corner, corner) > 0.005f ||
             fabsf(glm_quat_dot(rotation, zn_view->floating.rotation)) < 0.9999f;

  if (glide && far) {
    zns_home_animate_corner(&shell->home, view, corner, rotation, TILE_GLIDE_MS);
  } else {
    glm_quat_rotatev(rotation, offset, offset);
    glm_vec3_sub(corner, offset, center);
    zn_view_set_floating_pose(zn_view, center, rotation, ppm);
    zn_view_commit_appearance(zn_view);
  }
  zn_view->impl->set_size(zn_view, w * ppm, h * ppm);
}

static void
zns_tiling_retile(struct zn_shell *shell, bool glide)
{
  struct zns_tiling *self = &shell->tiling;
  struct zns_view *views[ZNS_TILE_MAX];
  int count = zns_tiling_collect(shell, views);
  if (count == 0) {
    self->count = 0;
    return;
  }
  // a window came or went: the others keep their part of the wall
  zns_tiling_sync(self, views, count);

  tile_t tiles[ZNS_TILE_MAX];
  zns_tiling_layout(self, self->ratio, tiles, NULL);
  struct zns_tiling_wall wall = {.width = self->width, .height = TILE_HEIGHT};
  glm_vec3_copy(self->head, wall.head);
  glm_vec3_copy(self->forward, wall.forward);
  for (int i = 0; i < count; i++) {
    zns_desktop_take_off(views[i]);  // the grid has it now
    vec3 corner;
    versor rotation;
    vec2 size;
    zns_tiling_get_spot(&wall, &tiles[i], corner, rotation, size);
    zns_tiling_fill_spot(shell, views[i], corner, rotation, size, 1, glide);
  }
}

static void
zns_tiling_handle_idle(void *data)
{
  struct zn_shell *shell = data;
  shell->tiling.idle = NULL;
  if (shell->tiling.enabled && !shell->tiling.resize.view &&
      !zns_overview_is_open(shell)) {  // (closing it schedules this again)
    zns_tiling_retile(shell, true);
  }
}

void
zns_tiling_schedule(struct zn_shell *shell)
{
  struct zn_server *server = zn_server_get_singleton();
  if (!shell->tiling.enabled || shell->tiling.idle) return;
  shell->tiling.idle =
      wl_event_loop_add_idle(server->loop, zns_tiling_handle_idle, shell);
}

void
zns_tiling_toggle(struct zn_shell *shell)
{
  zns_tiling_set_enabled(shell, !shell->tiling.enabled, true);
}

void
zns_tiling_set_enabled(struct zn_shell *shell, bool on, bool gather)
{
  struct zn_server *server = zn_server_get_singleton();
  struct zns_tiling *self = &shell->tiling;

  if (self->enabled == on) return;
  self->enabled = on;
  zn_info("Tiling %s%s", on ? "on" : "off", on && !gather ? " (kept out: stay out)" : "");
  if (!on) return;

  // a fresh wall with equal shares; gathering, every window goes in
  struct zns_view *view;
  if (gather) wl_list_for_each (view, &shell->view_list, link) view->untiled = false;
  self->count = 0;
  for (int i = 0; i < ZNS_TILE_MAX; i++) self->members[i] = NULL;

  // build the wall around where the user is and faces right now
  vec3 head = {0, 0.8f, 0}, forward = {0, 0, -1};
  versor rotation;
  if (zn_xr_input_get_head_pose(server->xr_input, head, rotation)) {
    glm_quat_rotatev(rotation, forward, forward);
  }
  forward[1] = 0;
  if (glm_vec3_norm(forward) < 0.1f) glm_vec3_copy((vec3){0, 0, -1}, forward);
  glm_vec3_normalize(forward);
  glm_vec3_copy(head, self->head);
  glm_vec3_copy(forward, self->forward);

  zns_tiling_retile(shell, true);
}

bool
zns_tiling_is_enabled(struct zn_shell *shell)
{
  return shell->tiling.enabled;
}

bool
zns_tiling_has(struct zn_shell *shell, struct zns_view *view)
{
  return shell->tiling.enabled && zns_tiling_takes_part(view);
}

void
zns_tiling_set_untiled(struct zn_shell *shell, struct zns_view *view, bool untiled)
{
  if (view->untiled == untiled) return;
  view->untiled = untiled;
  zns_tiling_schedule(shell);
}

void
zns_tiling_forget(struct zn_shell *shell, struct zns_view *view)
{
  struct zns_tiling *self = &shell->tiling;
  for (int i = 0; i < ZNS_TILE_MAX; i++)
    if (self->members[i] == view) self->members[i] = NULL;
  if (self->resize.view == view) self->resize.view = NULL;
}

void
zns_tiling_pull_out(struct zn_shell *shell, struct zns_view *view)
{
  if (!zns_tiling_has(shell, view)) return;
  view->untiled = true;
  zns_tiling_schedule(shell);
}

bool
zns_tiling_resize_begin(struct zn_shell *shell, struct zns_view *view)
{
  struct zns_tiling *self = &shell->tiling;
  if (!zns_tiling_has(shell, view)) return false;

  struct zns_view *views[ZNS_TILE_MAX];
  int count = zns_tiling_collect(shell, views);
  int index = -1;
  for (int i = 0; i < count; i++)
    if (views[i] == view) index = i;
  if (index < 0) return false;
  zns_tiling_sync(self, views, count);

  self->resize.view = view;
  self->resize.index = index;
  for (int i = 0; i < ZNS_TILE_MAX; i++) self->resize.ratio[i] = self->ratio[i];
  zns_tiling_layout(self, self->ratio, self->resize.tiles, self->resize.spaces);
  return true;
}

/** Moves split's dividing line to boundary (meters on the wall, along its axis). */
static void
zns_tiling_move_split(struct zns_tiling *self, int split, float boundary)
{
  tile_t tiles[ZNS_TILE_MAX], spaces[ZNS_TILE_MAX];
  zns_tiling_layout(self, self->ratio, tiles, spaces);
  tile_t *space = &spaces[split];
  float start = self->across[split] ? space->y : space->x;
  float length = self->across[split] ? space->h : space->w;
  if (length < 2 * TILE_MIN_SIDE) return;
  float first = boundary - start;
  if (first < TILE_MIN_SIDE) first = TILE_MIN_SIDE;
  if (first > length - TILE_MIN_SIDE) first = length - TILE_MIN_SIDE;
  self->ratio[split] = first / length;
}

void
zns_tiling_resize_update(
    struct zn_shell *shell, uint32_t edges, float dx, float dy)
{
  struct zns_tiling *self = &shell->tiling;
  if (!self->resize.view) return;
  int k = self->resize.index, n = self->count;
  tile_t *tiles = self->resize.tiles, *spaces = self->resize.spaces;
  for (int i = 0; i < ZNS_TILE_MAX; i++) self->ratio[i] = self->resize.ratio[i];

  // For each direction, the edge that can move: the one that is dragged if
  // it divides the wall, else the opposite one, which then moves the other
  // way as the window grows.
  int split[2] = {-1, -1};
  float boundary[2] = {0, 0};
  for (int axis = 0; axis < 2; axis++) {
    bool across = axis == 1;
    bool after = edges & (across ? WLR_EDGE_BOTTOM : WLR_EDGE_RIGHT);
    bool before = edges & (across ? WLR_EDGE_TOP : WLR_EDGE_LEFT);
    if (!after && !before) continue;
    int own = k < n - 1 && self->across[k] == across ? k : -1;
    int other = k - 1;  // the split that left it its space
    while (other >= 0 && self->across[other] != across) other--;
    int j = split[axis] = after ? (own >= 0 ? own : other)
                                : (other >= 0 ? other : own);
    if (j < 0) continue;
    boundary[axis] = across ? spaces[j].y + tiles[j].h : spaces[j].x + tiles[j].w;
    float delta = across ? dy : dx;
    boundary[axis] += (j == k) == after ? delta : -delta;
  }
  // the earlier split first: it shapes the space the later one divides
  int order[2] = {0, 1};
  if (split[1] >= 0 && (split[0] < 0 || split[1] < split[0])) {
    order[0] = 1;
    order[1] = 0;
  }
  for (int i = 0; i < 2; i++) {
    int axis = order[i];
    if (split[axis] >= 0) zns_tiling_move_split(self, split[axis], boundary[axis]);
  }
  zns_tiling_retile(shell, false);
}

void
zns_tiling_resize_end(struct zn_shell *shell)
{
  shell->tiling.resize.view = NULL;
}

void
zns_tiling_save_shares(struct zns_tiling *self, struct zns_tiling_shares *out)
{
  out->count = self->count;
  out->width = self->width;
  memcpy(out->members, self->members, sizeof out->members);
  memcpy(out->ratio, self->ratio, sizeof out->ratio);
  memcpy(out->across, self->across, sizeof out->across);
}

void
zns_tiling_load_shares(
    struct zns_tiling *self, const struct zns_tiling_shares *in)
{
  self->count = in->count;
  self->width = in->width;
  memcpy(self->members, in->members, sizeof self->members);
  memcpy(self->ratio, in->ratio, sizeof self->ratio);
  memcpy(self->across, in->across, sizeof self->across);
}

void
zns_tiling_fini(struct zns_tiling *self)
{
  if (self->idle) wl_event_source_remove(self->idle);
  self->idle = NULL;
}
