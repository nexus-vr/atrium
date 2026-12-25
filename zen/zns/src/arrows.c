#include "zns/arrows.h"

#include <cglm/quat.h>
#include <cglm/vec2.h>
#include <cglm/vec3.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/util/edges.h>
#include <zen-common.h>

#include "zen/input/input-manager.h"
#include "zen/input/seat.h"
#include "zen/scene.h"
#include "zen/server.h"
#include "zns/frame.h"
#include "zns/shell.h"
#include "zns/view.h"

#define STEP 0.05f  // meters
#define SMALL_STEP 0.01f
#define PUSH_PER_SCROLL 0.0006f  // ... per scrolled pixel
#define STEP_MSEC 90
#define ASIDE_MSEC 240
#define ASIDE_GAP 0.05f  // meters between its old place and the new one
#define NEAREST 0.3f     // meters from the eyes
#define FARTHEST 6.f
#define REPEAT_DELAY_MSEC 400
#define REPEAT_INTERVAL_MSEC 70

static struct wlr_seat *
zns_arrows_get_seat(void)
{
  return zn_server_get_singleton()->input_manager->seat->wlr_seat;
}

/** There, in front of what it overlaps there. */
static void
zns_arrows_put(struct zn_shell *shell, struct zns_view *view, vec3 center,
    versor rotation, float pixel_per_meter, uint32_t msec)
{
  zns_home_release_view(view);
  zns_home_animate_pose(
      &shell->home, view, center, rotation, pixel_per_meter, msec);
  view->comes_up = true;
  zns_desktop_restack(shell, true);
}

/** That many meters around the user to the right, up, and away from them. */
static void
zns_arrows_go(struct zn_shell *shell, struct zns_view *view, float right,
    float up, float away, uint32_t msec)
{
  if (view->snap.where != ZNS_SNAP_NONE) {  // off the wall, in its old size
    zns_home_release_view(view);
    zns_desktop_pull_off(view);
  }
  zns_tiling_pull_out(shell, view);

  vec3 head, forward, center;
  versor rotation, turn;
  float ppm;
  zns_home_get_viewer(head, forward);
  zns_home_get_rest(view, center, rotation, &ppm);
  glm_vec3_sub(center, head, center);
  float distance = fmaxf(hypotf(center[0], center[2]), NEAREST);
  float to = glm_clamp(distance + away, NEAREST, FARTHEST);
  glm_quatv(turn, -right / distance, (vec3){0, 1, 0});
  glm_quat_rotatev(turn, center, center);
  glm_quat_mul(turn, rotation, rotation);
  center[0] *= to / distance;
  center[1] += up;
  center[2] *= to / distance;
  glm_vec3_add(head, center, center);
  zns_arrows_put(shell, view, center, rotation, ppm, msec);
}

/** By a key, or `last` false: more is to come. */
static void
zns_arrows_move(
    struct zn_shell *shell, float right, float up, float away, bool last)
{
  struct zns_arrows *self = &shell->arrows;
  if (!self->resizes) {
    zns_arrows_go(shell, self->view, right, up, away, last ? STEP_MSEC : 0);
    return;
  }
  glm_vec2_add(self->moved, (vec2){right, -up}, self->moved);
  zns_resize_to(&self->resize, self->moved, last);
}

static void
zns_arrows_press(struct zn_shell *shell, uint32_t key)
{
  struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(zns_arrows_get_seat());
  bool small = keyboard &&
               (wlr_keyboard_get_modifiers(keyboard) & WLR_MODIFIER_CTRL);
  float step = small ? SMALL_STEP : STEP;
  zns_arrows_move(shell,
      key == KEY_RIGHT ? step : key == KEY_LEFT ? -step : 0,
      key == KEY_UP ? step : key == KEY_DOWN ? -step : 0,
      key == KEY_PAGEUP ? step : key == KEY_PAGEDOWN ? -step : 0, true);
}

/** A key is still held, or the stick was let go. */
static int
zns_arrows_handle_repeat(void *data)
{
  struct zn_shell *shell = data;
  struct zns_arrows *self = &shell->arrows;
  if (self->view == NULL) return 0;
  if (self->repeating != 0) {
    zns_arrows_press(shell, self->repeating);
    wl_event_source_timer_update(self->repeat_timer, REPEAT_INTERVAL_MSEC);
  } else if (self->resizes) {
    zns_resize_to(&self->resize, self->moved, true);
  }
  return 0;
}

void
zns_arrows_push(struct zn_shell *shell, float x, float y)
{
  struct zns_arrows *self = &shell->arrows;
  zns_arrows_move(
      shell, x * PUSH_PER_SCROLL, -y * PUSH_PER_SCROLL, 0, false);
  if (self->repeating == 0)
    wl_event_source_timer_update(self->repeat_timer, REPEAT_INTERVAL_MSEC);
}

static void
zns_arrows_handle_key(struct wlr_seat_keyboard_grab *grab, uint32_t time_msec,
    uint32_t key, uint32_t state)
{
  UNUSED(time_msec);
  struct zns_arrows *self = zn_container_of(grab, self, keys);
  struct zn_shell *shell = zn_container_of(self, shell, arrows);
  if (state != WL_KEYBOARD_KEY_STATE_PRESSED) {
    if (key == self->repeating) self->repeating = 0;
    return;
  }
  switch (key) {
    case KEY_ENTER:
    case KEY_KPENTER:
    case KEY_SPACE:
      zns_arrows_end(shell, true);
      break;
    case KEY_ESC:
      zns_arrows_end(shell, false);
      break;
    case KEY_LEFT:
    case KEY_RIGHT:
    case KEY_UP:
    case KEY_DOWN:
    case KEY_PAGEUP:
    case KEY_PAGEDOWN:
      self->repeating = key;
      wl_event_source_timer_update(self->repeat_timer, REPEAT_DELAY_MSEC);
      zns_arrows_press(shell, key);
      break;
    default:
      break;
  }
}

/** The keyboard goes to another window. */
static void
zns_arrows_handle_enter(struct wlr_seat_keyboard_grab *grab,
    struct wlr_surface *surface, uint32_t keycodes[], size_t count,
    struct wlr_keyboard_modifiers *modifiers)
{
  struct zns_arrows *self = zn_container_of(grab, self, keys);
  struct zn_shell *shell = zn_container_of(self, shell, arrows);
  bool other = surface != grab->seat->keyboard_state.focused_surface;
  wlr_seat_keyboard_enter(grab->seat, surface, keycodes, count, modifiers);
  if (other) zns_arrows_end(shell, true);
}

static void
zns_arrows_handle_clear_focus(struct wlr_seat_keyboard_grab *grab)
{
  struct zns_arrows *self = zn_container_of(grab, self, keys);
  struct zn_shell *shell = zn_container_of(self, shell, arrows);
  wlr_seat_keyboard_clear_focus(grab->seat);
  zns_arrows_end(shell, true);
}

static void
zns_arrows_handle_modifiers(struct wlr_seat_keyboard_grab *grab,
    struct wlr_keyboard_modifiers *modifiers)
{
  wlr_seat_keyboard_send_modifiers(grab->seat, modifiers);
}

static const struct wlr_keyboard_grab_interface keys_implementation = {
    .enter = zns_arrows_handle_enter,
    .clear_focus = zns_arrows_handle_clear_focus,
    .key = zns_arrows_handle_key,
    .modifiers = zns_arrows_handle_modifiers,
};

/** Not one that is pinned, away, or in the hand. */
static bool
zns_arrows_can_move(struct zns_view *view)
{
  struct zn_view *zn_view = view->zn_view;
  return zns_desktop_is_app(view) && zn_view->floating.placed &&
         !zn_view_is_absent(zn_view) && !zn_view->floating.locked &&
         !zn_view->fullscreen.active && !view->held;
}

void
zns_arrows_start(struct zn_shell *shell, struct zns_view *view, bool resize)
{
  struct zns_arrows *self = &shell->arrows;
  struct zn_server *server = zn_server_get_singleton();
  zns_overview_close(shell, NULL);
  zns_arrows_end(shell, true);
  if (!resize) view = zns_view_get_root(view);  // its dialogs come along
  zns_frame_update(view);
  struct zn_view_frame *frame = &view->zn_view->floating.frame;
  if (!zns_arrows_can_move(view) || (resize && frame->movable == 0)) return;
  struct zns_view *focused = zns_desktop_find(shell, server->scene->focused_view);
  if (focused == NULL || zns_view_get_root(focused) != zns_view_get_root(view))
    zn_scene_set_focused_view(server->scene, view->zn_view);

  zns_desktop_note_rest(shell, view);
  zns_home_get_rest(view, self->center, self->rotation, &self->pixel_per_meter);
  self->where = view->snap.where;
  self->tiled = zns_tiling_has(shell, view);
  self->view = view;
  self->resizes = resize;
  self->repeating = 0;
  if (self->repeat_timer == NULL)
    self->repeat_timer = wl_event_loop_add_timer(
        server->loop, zns_arrows_handle_repeat, shell);

  if (resize) {  // on the wall, the edges it shares there
    uint32_t edges = frame->movable;
    if (edges & WLR_EDGE_RIGHT) edges &= ~WLR_EDGE_LEFT;
    if (edges & WLR_EDGE_BOTTOM) edges &= ~WLR_EDGE_TOP;
    bool side = edges & (WLR_EDGE_LEFT | WLR_EDGE_RIGHT);
    view->hover_at = (side ? view->area.height : view->area.width) /
                     view->zn_view->floating.pixel_per_meter / 2.f;
    glm_vec2_zero(self->moved);
    zns_resize_begin(&self->resize, view, edges);
  } else {
    view->held = true;
    zns_frame_update(view);
  }
  self->keys.interface = &keys_implementation;
  wlr_seat_keyboard_start_grab(zns_arrows_get_seat(), &self->keys);
}

static void
zns_arrows_let_go(struct zns_arrows *self)
{
  struct wlr_seat *seat = zns_arrows_get_seat();
  self->view = NULL;
  if (seat->keyboard_state.grab == &self->keys)
    wlr_seat_keyboard_end_grab(seat);
}

void
zns_arrows_end(struct zn_shell *shell, bool keep)
{
  struct zns_arrows *self = &shell->arrows;
  struct zns_view *view = self->view;
  if (view == NULL) return;
  zns_arrows_let_go(self);

  if (self->resizes) {
    if (!keep) glm_vec2_zero(self->moved);
    zns_resize_to(&self->resize, self->moved, true);
    zns_resize_end(&self->resize);
    return;
  }
  if (!keep && view->snap.where != self->where) {
    zns_desktop_snap(shell, view, self->where);
  } else if (!keep && self->tiled) {
    zns_tiling_set_untiled(shell, view, false);
  } else if (!keep) {
    zns_arrows_put(shell, view, self->center, self->rotation,
        self->pixel_per_meter, ASIDE_MSEC);
  }
  view->held = false;
  zns_frame_update(view);
}

void
zns_arrows_forget(struct zn_shell *shell, struct zns_view *view)
{
  if (shell->arrows.view != view) return;
  if (shell->arrows.resizes) zns_tiling_resize_end(shell);
  zns_arrows_let_go(&shell->arrows);
}

void
zns_arrows_fini(struct zn_shell *shell)
{
  if (shell->arrows.repeat_timer)
    wl_event_source_remove(shell->arrows.repeat_timer);
}

void
zns_arrows_step_aside(
    struct zn_shell *shell, struct zns_view *view, int x, int y)
{
  zns_overview_close(shell, NULL);
  zns_arrows_end(shell, true);
  view = zns_view_get_root(view);
  if (!zns_arrows_can_move(view)) return;
  bool off_wall = view->snap.where != ZNS_SNAP_NONE;
  float width = off_wall ? view->snap.width : view->area.width;
  float height = off_wall ? view->snap.height : view->area.height;
  vec3 center;
  versor rotation;
  float ppm = view->snap.pixel_per_meter;
  if (!off_wall) zns_home_get_rest(view, center, rotation, &ppm);
  zns_arrows_go(shell, view, x * (width / ppm + ASIDE_GAP),
      y * (height / ppm + ASIDE_GAP), 0, ASIDE_MSEC);
}
