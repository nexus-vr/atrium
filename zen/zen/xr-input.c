#include "zen/xr-input.h"

#include "zen/hook.h"

#include <cglm/quat.h>
#include <cglm/vec3.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <string.h>
#include <time.h>
#include <zen-common.h>

#include "zen/appearance/system.h"
#include "zen/board.h"
#include "zen/cursor.h"
#include "zen/input/click-assist.h"
#include "zen/input/input-manager.h"
#include "zen/input/seat.h"
#include "zen/input/text-input.h"
#include "zen/ray.h"
#include "zen/scene.h"
#include "zen/server.h"
#include "zen/shell/shell.h"
#include "zen/view.h"

// Trigger / pinch hysteresis so a half-pressed trigger does not chatter.
#define SELECT_PRESS_THRESHOLD 0.75f
#define SELECT_RELEASE_THRESHOLD 0.35f

// The controller only takes the ray from the mouse when it moves more than
// this. Keeps a resting controller from fighting the mouse.
#define TAKEOVER_DISTANCE 0.004f  // meters
#define TAKEOVER_ANGLE 0.006f     // radians

// Hands jitter more than controllers, so their aim is smoothed.
#define HAND_SMOOTHING 0.45f  // weight of the newest sample

// For this long after a press the ray stays put while the hand moves less than
// that: two pulls with a shaky hand are a double click, and a click no drag.
#define STEADY_MSEC 400
#define STEADY_DISTANCE 0.03f  // meters
#define STEADY_ANGLE 0.02f     // radians

#define THUMBSTICK_DEADZONE 0.2f
#define SCROLL_SPEED 900.0     // pixels per second at full tilt
#define SCROLL_MAX_STEP_MS 50  // avoid huge jumps after a pause
#define HAND_SCROLL_SPEED 2000.f  // pixels per meter, 1 m ahead of the hand

#define ESCAPE_HOLD_MSEC 400  // B held this long is Escape

// Grip hysteresis, and the circle (about where the windows are) whose point
// under the ray the workspace follows while spinning: turning the wrist and
// sweeping the arm both move that point.
#define GRIP_PRESS_THRESHOLD 0.7f
#define GRIP_RELEASE_THRESHOLD 0.4f
#define SPIN_RADIUS 1.1f  // meters
// A grip held for the stick or trigger moves the hand a little, but not the
// room: that starts after this turn.
#define SPIN_START_ANGLE (3.f * GLM_PIf / 180.f)
#define STICK_STEP_THRESHOLD 0.7f

static uint32_t
zn_xr_input_now_msec(void)
{
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint32_t)((int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

/**
 * A head that moved (2 cm, or turned 3 degrees, since the last time) means
 * someone is wearing the headset: it keeps the screen from locking. A
 * headset on a table holds still.
 */
static void
zn_xr_input_note_head_activity(struct zn_xr_input *self)
{
  if (!self->has_activity_head) {
    glm_vec3_copy(self->head_position, self->activity_head_position);
    glm_quat_copy(self->head_rotation, self->activity_head_rotation);
    self->has_activity_head = true;
    return;
  }
  float moved =
      glm_vec3_distance(self->head_position, self->activity_head_position);
  float dot =
      fabsf(glm_quat_dot(self->head_rotation, self->activity_head_rotation));
  float turned = 2.f * acosf(fminf(dot, 1.f));
  if (moved < 0.02f && turned < glm_rad(3.f)) return;
  glm_vec3_copy(self->head_position, self->activity_head_position);
  glm_quat_copy(self->head_rotation, self->activity_head_rotation);
  zn_server_note_activity();
}

/** On the on-screen keyboard every small move may mean the next key. */
static bool
zn_xr_input_is_on_keyboard(void)
{
  struct zn_cursor *cursor = zn_server_get_singleton()->scene->cursor;
  struct zn_view *view = NULL;
  if (cursor->board == NULL) return false;
  zn_board_get_surface_at(
      cursor->board, cursor->x, cursor->y, NULL, NULL, &view);
  const char *app_id =
      view && view->impl->get_app_id ? view->impl->get_app_id(view) : NULL;
  return app_id && strcmp(app_id, "dev.atrium.Keyboard") == 0;
}

static void
zn_xr_input_send_button(struct zn_xr_input *self, uint32_t time_msec,
    uint32_t button, bool pressed)
{
  struct zn_server *server = zn_server_get_singleton();
  struct zn_ray *ray = server->scene->ray;
  struct zn_seat *seat = server->input_manager->seat;

  if (pressed) {
    // what is under the ray now: a window may have come or gone since the
    // hand last moved
    if (seat->pressing_button_count == 0)
      ray->grab->impl->motion_relative(
          ray->grab, (vec3){0, 0, 0}, 0, 0, time_msec);
    bool on_keyboard = zn_xr_input_is_on_keyboard();
    seat->pressing_button_count++;
    self->steady = !on_keyboard;
    self->press_msec = time_msec;
    if (button == BTN_LEFT && !on_keyboard &&
        server->input_manager->text_input_relay)
      zn_text_input_relay_note_click(server->input_manager->text_input_relay);
  } else if (seat->pressing_button_count > 0) {
    seat->pressing_button_count--;
  }

  ray->grab->impl->button(ray->grab, time_msec, button,
      pressed ? WLR_BUTTON_PRESSED : WLR_BUTTON_RELEASED);
  ray->grab->impl->frame(ray->grab);
}

static void
zn_xr_input_send_click(uint32_t button, bool pressed)
{
  zn_xr_input_send_button(zn_server_get_singleton()->xr_input,
      zn_xr_input_now_msec(), button, pressed);
}

/** What the hand does, unless the help for clicking makes something of it. */
static void
zn_xr_input_note_button(struct zn_xr_input *self, uint32_t time_msec,
    uint32_t button, bool pressed)
{
  if (!zn_click_assist_note_button(button, pressed,
          !zn_xr_input_is_on_keyboard(), zn_xr_input_send_click))
    zn_xr_input_send_button(self, time_msec, button, pressed);
}

/**
 * The trigger pulled while the grip is held: the window under the ray is
 * carried, wherever it is held. The app doesn't hear of this trigger.
 */
static void
zn_xr_input_carry(struct zn_xr_input *self, uint32_t time_msec)
{
  struct zn_server *server = zn_server_get_singleton();
  zn_click_assist_note_button(BTN_LEFT, true, false, zn_xr_input_send_click);
  self->carrying = self->grip_used = self->steady = true;
  self->press_msec = time_msec;
  server->input_manager->seat->pressing_button_count++;
  zn_shell_command(server->shell, "carry");
}

static void
zn_xr_input_release_select(
    struct zn_xr_input *self, int hand, uint32_t time_msec)
{
  struct zn_server *server = zn_server_get_singleton();
  struct zn_seat *seat = server->input_manager->seat;
  struct zn_ray *ray = server->scene->ray;

  if (!self->select_down[hand]) return;
  self->select_down[hand] = false;
  bool carrying = self->carrying;
  self->carrying = false;
  if (carrying && ray->grab == ray->default_grab) {  // nothing was carried
    if (seat->pressing_button_count > 0) seat->pressing_button_count--;
    zn_click_assist_note_button(BTN_LEFT, false, false, zn_xr_input_send_click);
    return;
  }
  zn_xr_input_note_button(self, time_msec, BTN_LEFT, false);
}

/** Releases every button this module is holding, e.g. on hand switch. */
static void
zn_xr_input_release_all(struct zn_xr_input *self, uint32_t time_msec)
{
  for (int hand = 0; hand < 2; hand++) {
    zn_xr_input_release_select(self, hand, time_msec);
    if (self->stick_button[hand]) {
      zn_xr_input_note_button(
          self, time_msec, self->stick_button[hand], false);
      self->stick_button[hand] = 0;
    }
  }
}

static float
zn_xr_input_select_value(const struct znr_xr_pointer *pointer)
{
  return pointer->active ? pointer->select : 0.0f;
}

/** A bare hand's thumb and ring finger, held: it pulls the page along. */
static bool
zn_xr_input_is_hand_scroll(const struct znr_xr_pointer *pointer)
{
  return pointer->active && pointer->source == ZNR_XR_POINTER_SOURCE_HAND &&
         (pointer->buttons & ZNR_XR_BUTTON_A);
}

static void
zn_xr_input_take_ray(struct zn_xr_input *self, int hand, uint32_t time)
{
  zn_xr_input_release_all(self, time);
  zn_click_assist_stop();
  self->active_hand = hand;
  self->has_smoothed = self->steady = self->hand_scrolling = false;
}

/**
 * Picks the hand that owns the ray: the last one to do something where it
 * points (trigger, stick pressed in, a page pulled along).
 */
static void
zn_xr_input_update_active_hand(
    struct zn_xr_input *self, struct znr_xr_input_state *state, uint32_t time)
{
  for (int hand = 0; hand < 2; hand++) {
    const struct znr_xr_pointer *pointer = &state->hands[hand];
    float select = zn_xr_input_select_value(pointer);
    bool was_held = self->trigger_held[hand];
    if (select > SELECT_PRESS_THRESHOLD) {
      self->trigger_held[hand] = true;
    } else if (select < SELECT_RELEASE_THRESHOLD) {
      self->trigger_held[hand] = false;
    }
    bool other_held = self->other_held[hand];
    self->other_held[hand] =
        (pointer->active && (pointer->buttons & ZNR_XR_BUTTON_THUMBSTICK)) ||
        zn_xr_input_is_hand_scroll(pointer);

    bool known = self->trigger_known[hand];
    self->trigger_known[hand] = true;
    // a pull that was already on when we first saw the hand isn't fresh
    bool fresh_pull = known && ((!was_held && self->trigger_held[hand]) ||
                                   (!other_held && self->other_held[hand]));
    if (fresh_pull && hand != self->active_hand) {
      zn_xr_input_take_ray(self, hand, time);
      return;
    }
  }

  if (self->active_hand >= 0 && state->hands[self->active_hand].active) return;

  // Current hand lost tracking (or none yet): prefer the right hand.
  int hand = state->hands[1].active ? 1 : state->hands[0].active ? 0 : -1;
  if (hand != self->active_hand) zn_xr_input_take_ray(self, hand, time);
}

static void
zn_xr_input_update_ray(struct zn_xr_input *self,
    const struct znr_xr_pointer *pointer, uint32_t time_msec)
{
  struct zn_server *server = zn_server_get_singleton();
  struct zn_ray *ray = server->scene->ray;

  vec3 origin = {
      pointer->aim.position[0],
      pointer->aim.position[1],
      pointer->aim.position[2],
  };
  versor orientation = {
      pointer->aim.orientation[0],
      pointer->aim.orientation[1],
      pointer->aim.orientation[2],
      pointer->aim.orientation[3],
  };
  vec3 forward = {0.0f, 0.0f, -1.0f};
  vec3 direction;
  glm_quat_normalize(orientation);
  glm_quat_rotatev(orientation, forward, direction);
  glm_vec3_normalize(direction);

  if (pointer->source == ZNR_XR_POINTER_SOURCE_HAND) {
    if (self->has_smoothed) {
      glm_vec3_lerp(
          self->smoothed_origin, origin, HAND_SMOOTHING, self->smoothed_origin);
      glm_vec3_lerp(self->smoothed_direction, direction, HAND_SMOOTHING,
          self->smoothed_direction);
      glm_vec3_normalize(self->smoothed_direction);
    } else {
      glm_vec3_copy(origin, self->smoothed_origin);
      glm_vec3_copy(direction, self->smoothed_direction);
      self->has_smoothed = true;
    }
    glm_vec3_copy(self->smoothed_origin, origin);
    glm_vec3_copy(self->smoothed_direction, direction);
  }

  if (self->has_applied) {
    float moved = glm_vec3_distance(origin, self->applied_origin);
    float turned = glm_vec3_angle(direction, self->applied_direction);
    if (moved < TAKEOVER_DISTANCE && turned < TAKEOVER_ANGLE) return;
    self->steady = self->steady &&
                   time_msec - self->press_msec < STEADY_MSEC &&
                   moved < STEADY_DISTANCE && turned < STEADY_ANGLE;
    if (self->steady) return;
  }

  vec3 point;
  glm_vec3_add(origin, direction, point);
  if (zn_click_assist_note_motion(point, zn_xr_input_send_click)) return;

  float polar = acosf(glm_clamp(direction[1], -1.0f, 1.0f));
  float azimuthal = atan2f(-direction[2], direction[0]);
  if (azimuthal < 0) azimuthal += 2 * GLM_PI;

  // The ray grabs take relative motion (that is what the mouse sends), so
  // move the ray by the difference between where it is and where the
  // controller points. Every grab (focus, drag, board move) then just works.
  vec3 delta_origin;
  glm_vec3_sub(origin, ray->origin, delta_origin);
  float delta_polar = polar - ray->angle.polar;
  float delta_azimuthal = azimuthal - ray->angle.azimuthal;
  while (delta_azimuthal > GLM_PI) delta_azimuthal -= 2 * GLM_PI;
  while (delta_azimuthal < -GLM_PI) delta_azimuthal += 2 * GLM_PI;

  ray->grab->impl->motion_relative(
      ray->grab, delta_origin, delta_polar, delta_azimuthal, time_msec);
  ray->grab->impl->frame(ray->grab);

  glm_vec3_copy(origin, self->applied_origin);
  glm_vec3_copy(direction, self->applied_direction);
  self->has_applied = true;
}

/** The grip is held, and not to slide the bar: the rest means other things. */
static bool
zn_xr_input_is_gripping(struct zn_xr_input *self, int hand)
{
  return self->grip_down[hand] && self->bar_hand != hand;
}

static void
zn_xr_input_update_buttons(struct zn_xr_input *self, int hand,
    const struct znr_xr_pointer *pointer, uint32_t time_msec)
{
  bool gripping = zn_xr_input_is_gripping(self, hand);
  float select = zn_xr_input_select_value(pointer);
  if (!self->select_down[hand] && select > SELECT_PRESS_THRESHOLD) {
    self->select_down[hand] = true;
    if (gripping) {
      zn_xr_input_carry(self, time_msec);
    } else {
      zn_xr_input_note_button(self, time_msec, BTN_LEFT, true);
    }
  } else if (self->select_down[hand] && select < SELECT_RELEASE_THRESHOLD) {
    zn_xr_input_release_select(self, hand, time_msec);
  }

  // The stick pressed in: a right click, with the grip a middle click.
  bool stick = pointer->active && (pointer->buttons & ZNR_XR_BUTTON_THUMBSTICK);
  if (stick && !self->stick_button[hand]) {
    self->stick_button[hand] = gripping ? BTN_MIDDLE : BTN_RIGHT;
    if (gripping) self->grip_used = true;
    zn_xr_input_note_button(self, time_msec, self->stick_button[hand], true);
  } else if (!stick && self->stick_button[hand]) {
    zn_xr_input_note_button(self, time_msec, self->stick_button[hand], false);
    self->stick_button[hand] = 0;
  }
}

static void
zn_xr_input_send_scroll(uint32_t time_msec, double right, double down)
{
  struct zn_ray *ray = zn_server_get_singleton()->scene->ray;
  if (down != 0) {
    ray->grab->impl->axis(ray->grab, time_msec, WLR_AXIS_SOURCE_CONTINUOUS,
        WLR_AXIS_ORIENTATION_VERTICAL, down, 0);
  }
  if (right != 0) {
    ray->grab->impl->axis(ray->grab, time_msec, WLR_AXIS_SOURCE_CONTINUOUS,
        WLR_AXIS_ORIENTATION_HORIZONTAL, right, 0);
  }
  if (down != 0 || right != 0) ray->grab->impl->frame(ray->grab);
}

static void
zn_xr_input_update_scroll(struct zn_xr_input *self, int hand,
    const struct znr_xr_pointer *pointer, uint32_t time_msec)
{
  uint32_t elapsed = time_msec - self->last_scroll_msec;
  self->last_scroll_msec = time_msec;
  if (elapsed > SCROLL_MAX_STEP_MS) elapsed = SCROLL_MAX_STEP_MS;

  // Pressing the stick in is a right click; don't let the tilt of that press
  // scroll the page under it. Nor a push that made a step with the grip held;
  // only a window being carried then still goes nearer and further.
  if (pointer->buttons & ZNR_XR_BUTTON_THUMBSTICK) return;
  if (self->stick_spent[hand]) return;
  if (zn_xr_input_is_gripping(self, hand) && !self->select_down[hand]) return;

  float x = pointer->thumbstick[0];
  float y = pointer->thumbstick[1];
  if (fabsf(x) < THUMBSTICK_DEADZONE) x = 0;
  if (fabsf(y) < THUMBSTICK_DEADZONE) y = 0;
  // Push up to scroll up, like a touchpad.
  zn_xr_input_send_scroll(time_msec, x * SCROLL_SPEED * elapsed / 1000.0,
      -y * SCROLL_SPEED * elapsed / 1000.0);
}

/** Desktop actions on buttons, whichever hand is pointing. */
static void
zn_xr_input_update_actions(struct zn_xr_input *self,
    const struct znr_xr_input_state *state, uint32_t time_msec)
{
  const struct znr_xr_pointer *left = &state->hands[0];
  const struct znr_xr_pointer *right = &state->hands[1];
  struct zn_server *server = zn_server_get_singleton();

  if ((left->active && left->buttons) || (right->active && right->buttons)) {
    zn_server_note_activity();
  }
  if (server->screen_locked) {  // the lock screen: only point and click
    if (self->dictate_down) zn_hook_run("dictate-stop", NULL);
    self->home_down = self->enter_down = self->dictate_down = false;
    self->overview_down = self->escape_down = false;
    return;
  }

  bool controllers[2], home = false, escape = false;
  for (int hand = 0; hand < 2; hand++) {
    const struct znr_xr_pointer *pointer = &state->hands[hand];
    controllers[hand] = pointer->active &&
                        pointer->source == ZNR_XR_POINTER_SOURCE_CONTROLLER;
    if (!pointer->active) continue;
    if (pointer->buttons & ZNR_XR_BUTTON_X) home = true;
    if (!controllers[hand] && (pointer->buttons & ZNR_XR_BUTTON_B))
      escape = true;
  }
  if (home && !self->home_down) zn_hook_run("home-toggle", NULL);
  self->home_down = home;
  if (escape && !self->escape_down) zn_hook_run("b-button", "hold");
  self->escape_down = escape;

  bool overview = controllers[0] && (left->buttons & ZNR_XR_BUTTON_Y);
  if (overview && !self->overview_down)
    zn_shell_command(server->shell, "overview toggle");
  self->overview_down = overview;

  // B on the right controller presses Enter (e.g. sends what you dictated)
  // when let go, or Escape once it is held long enough
  bool enter = controllers[1] && (right->buttons & ZNR_XR_BUTTON_B);
  if (enter && !self->enter_down) {
    self->enter_msec = time_msec;
    self->enter_spent = false;
  } else if (enter && !self->enter_spent &&
             time_msec - self->enter_msec >= ESCAPE_HOLD_MSEC) {
    self->enter_spent = true;
    zn_hook_run("b-button", "hold");
  } else if (!enter && self->enter_down && !self->enter_spent &&
             controllers[1]) {
    zn_hook_run("b-button", NULL);
  }
  self->enter_down = enter;

  bool dictate = controllers[1] && (right->buttons & ZNR_XR_BUTTON_A);
  if (dictate != self->dictate_down) {
    zn_hook_run(dictate ? "dictate-start" : "dictate-stop", NULL);
  }
  self->dictate_down = dictate;
}

/** Where the controller's aim ray starts and which way it points. */
static void
zn_xr_input_get_aim(
    const struct znr_xr_pointer *pointer, vec3 origin, vec3 direction)
{
  versor orientation = {pointer->aim.orientation[0],
      pointer->aim.orientation[1], pointer->aim.orientation[2],
      pointer->aim.orientation[3]};
  glm_quat_normalize(orientation);
  glm_quat_rotatev(orientation, (vec3){0, 0, -1}, direction);
  glm_vec3_copy((vec3){pointer->aim.position[0], pointer->aim.position[1],
                    pointer->aim.position[2]},
      origin);
}

/**
 * Thumb and ring finger pull the page along, like a finger on glass. The ray
 * stays where it was: that is the page that moves.
 */
static bool
zn_xr_input_update_hand_scroll(struct zn_xr_input *self,
    const struct znr_xr_pointer *pointer, uint32_t time_msec)
{
  if (!zn_xr_input_is_hand_scroll(pointer)) {
    self->hand_scrolling = false;
    return false;
  }

  vec3 origin, direction, point, moved, right, up;
  zn_xr_input_get_aim(pointer, origin, direction);
  glm_vec3_add(origin, direction, point);
  if (!self->hand_scrolling) glm_vec3_copy(point, self->scroll_point);
  self->hand_scrolling = true;
  glm_vec3_sub(point, self->scroll_point, moved);
  glm_vec3_scale(moved, HAND_SMOOTHING, moved);
  glm_vec3_add(self->scroll_point, moved, self->scroll_point);

  glm_vec3_crossn(direction, (vec3){0, 1, 0}, right);
  glm_vec3_cross(right, direction, up);
  zn_xr_input_send_scroll(time_msec,
      -glm_vec3_dot(moved, right) * HAND_SCROLL_SPEED,
      glm_vec3_dot(moved, up) * HAND_SCROLL_SPEED);
  return true;
}

/**
 * Which way, around the pivot, the ray meets a circle of SPIN_RADIUS (its
 * angle counterclockwise from -z, seen from above).
 */
static float
zn_xr_input_spin_yaw(const struct znr_xr_pointer *pointer, vec3 pivot)
{
  versor orientation = {pointer->aim.orientation[0],
      pointer->aim.orientation[1], pointer->aim.orientation[2],
      pointer->aim.orientation[3]};
  glm_quat_normalize(orientation);
  vec3 direction;
  glm_quat_rotatev(orientation, (vec3){0, 0, -1}, direction);

  float ox = pointer->aim.position[0] - pivot[0];
  float oz = pointer->aim.position[2] - pivot[2];
  float dx = direction[0], dz = direction[2];
  float a = dx * dx + dz * dz;
  float b = 2 * (ox * dx + oz * dz);
  float c = ox * ox + oz * oz - SPIN_RADIUS * SPIN_RADIUS;
  float discriminant = b * b - 4 * a * c;
  if (a > 1e-4f && discriminant >= 0) {
    float t = (-b + sqrtf(discriminant)) / (2 * a);
    return atan2f(-(ox + t * dx), -(oz + t * dz));
  }
  return atan2f(-dx, -dz);  // straight up or down: which way it points
}

/** Grip held and the stick pushed all the way: one step for each push. */
static void
zn_xr_input_update_stick_step(struct zn_xr_input *self, int hand,
    const struct znr_xr_pointer *pointer)
{
  float x = pointer->thumbstick[0], y = pointer->thumbstick[1];
  if (self->stick_spent[hand] || self->select_down[hand] ||
      (pointer->buttons & ZNR_XR_BUTTON_THUMBSTICK) ||
      fmaxf(fabsf(x), fabsf(y)) < STICK_STEP_THRESHOLD)
    return;
  self->stick_spent[hand] = self->grip_used = true;
  zn_shell_command(zn_server_get_singleton()->shell,
      fabsf(x) > fabsf(y) ? (x > 0 ? "workspace next" : "workspace prev")
                          : (y > 0 ? "overview toggle" : "switch last"));
}

/** The grip: turns the room, slides the bar, or waits for stick and trigger. */
static void
zn_xr_input_update_grip(
    struct zn_xr_input *self, const struct znr_xr_input_state *state)
{
  struct zn_server *server = zn_server_get_singleton();

  for (int hand = 0; hand < 2; hand++) {
    const struct znr_xr_pointer *pointer = &state->hands[hand];
    bool usable = pointer->active &&
                  pointer->source == ZNR_XR_POINTER_SOURCE_CONTROLLER;
    float threshold = self->grip_down[hand] ? GRIP_RELEASE_THRESHOLD
                                            : GRIP_PRESS_THRESHOLD;
    bool down = usable && pointer->squeeze > threshold;
    vec3 origin, direction;
    zn_xr_input_get_aim(pointer, origin, direction);
    if (hypotf(pointer->thumbstick[0], pointer->thumbstick[1]) <
        THUMBSTICK_DEADZONE) {
      self->stick_spent[hand] = false;
    } else if (down && !self->grip_down[hand]) {
      self->stick_spent[hand] = true;  // it was scrolling: let go first
    }

    // on the top bar, the grip moves it up and down instead
    if (down && !self->grip_down[hand] && self->spin_hand < 0 &&
        self->bar_hand < 0 &&
        zn_shell_grab_bar(server->shell, origin, direction)) {
      self->bar_hand = hand;
    } else if (self->bar_hand == hand) {
      if (down) {
        zn_shell_drag_bar(server->shell, direction);
      } else {
        self->bar_hand = -1;
        zn_shell_release_bar(server->shell);
      }
    } else if (down && !self->grip_down[hand] && self->spin_hand < 0) {
      self->spin_hand = hand;
      self->spinning = self->grip_used = false;
      if (self->has_head) {
        glm_vec3_copy(self->head_position, self->spin_pivot);
      } else {
        glm_vec3_copy((vec3){0, 0.8f, 0}, self->spin_pivot);
      }
      self->spin_last_yaw = zn_xr_input_spin_yaw(pointer, self->spin_pivot);
    } else if (!down && self->spin_hand == hand) {
      self->spin_hand = -1;
    } else if (down && self->spin_hand == hand) {
      zn_xr_input_update_stick_step(self, hand, pointer);
      float yaw = zn_xr_input_spin_yaw(pointer, self->spin_pivot);
      float delta = yaw - self->spin_last_yaw;
      while (delta > M_PI) delta -= 2 * M_PI;
      while (delta < -M_PI) delta += 2 * M_PI;
      if (self->spinning && !self->grip_used) {
        self->spin_last_yaw = yaw;
        if (fabsf(delta) > 1e-4f) {
          zn_shell_spin(server->shell, self->spin_pivot, delta);
        }
      } else if (fabsf(delta) > SPIN_START_ANGLE) {
        self->spinning = true;
        self->spin_last_yaw = yaw;
      }
    }
    self->grip_down[hand] = down;
  }
}

/** Nothing is gripped any more: the headset went away, or the lock came. */
static void
zn_xr_input_drop_grip(struct zn_xr_input *self)
{
  struct zn_server *server = zn_server_get_singleton();
  self->grip_down[0] = self->grip_down[1] = false;
  self->spin_hand = -1;
  if (self->bar_hand >= 0 && server->shell) zn_shell_release_bar(server->shell);
  self->bar_hand = -1;
}

static void
zn_xr_input_handle_xr_input(struct wl_listener *listener, void *data)
{
  struct zn_xr_input *self =
      zn_container_of(listener, self, xr_input_listener);
  struct znr_xr_input_state *state = data;
  struct zn_server *server = zn_server_get_singleton();

  if (state->head_valid) {
    self->has_head = true;
    glm_vec3_copy((vec3){state->head.position[0], state->head.position[1],
                      state->head.position[2]},
        self->head_position);
    glm_quat_init(self->head_rotation, state->head.orientation[0],
        state->head.orientation[1], state->head.orientation[2],
        state->head.orientation[3]);
    glm_quat_normalize(self->head_rotation);
  }

  if (server->display_system != ZN_DISPLAY_SYSTEM_IMMERSIVE) return;

  if (state->head_valid) {
    zn_shell_follow_head(server->shell);
    zn_xr_input_note_head_activity(self);
  }

  uint32_t time_msec = zn_xr_input_now_msec();

  zn_xr_input_update_actions(self, state, time_msec);
  if (server->screen_locked) {
    zn_xr_input_drop_grip(self);
  } else {
    zn_xr_input_update_grip(self, state);
  }
  zn_xr_input_update_active_hand(self, state, time_msec);
  if (self->active_hand < 0) return;

  const struct znr_xr_pointer *pointer = &state->hands[self->active_hand];

  // Move first so that a click lands where the user is pointing.
  if (!zn_xr_input_update_hand_scroll(self, pointer, time_msec)) {
    zn_xr_input_update_ray(self, pointer, time_msec);
  }
  zn_xr_input_update_buttons(self, self->active_hand, pointer, time_msec);

  if (pointer->source == ZNR_XR_POINTER_SOURCE_CONTROLLER) {
    zn_xr_input_update_scroll(self, self->active_hand, pointer, time_msec);
  }
}

static void
zn_xr_input_reset(struct zn_xr_input *self)
{
  self->active_hand = -1;
  self->trigger_held[0] = self->trigger_held[1] = false;
  self->trigger_known[0] = self->trigger_known[1] = false;
  self->has_applied = false;
  self->has_smoothed = false;
  self->last_scroll_msec = zn_xr_input_now_msec();
  self->has_head = false;

  // the headset went away mid push-to-talk: stop listening
  if (self->dictate_down) zn_hook_run("dictate-stop", NULL);
  self->dictate_down = false;
  self->home_down = self->overview_down = self->escape_down = false;
  self->enter_down = false;
  self->steady = self->hand_scrolling = false;
  zn_xr_input_drop_grip(self);
}

bool
zn_xr_input_get_head_pose(
    struct zn_xr_input *self, vec3 position, versor rotation)
{
  if (self == NULL || !self->has_head) return false;
  glm_vec3_copy(self->head_position, position);
  glm_quat_copy(self->head_rotation, rotation);
  return true;
}

static void
zn_xr_input_handle_session_created(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_xr_input *self =
      zn_container_of(listener, self, session_created_listener);
  struct zn_server *server = zn_server_get_singleton();
  struct znr_session *session =
      zna_system_get_current_session(server->appearance_system);
  if (session == NULL) return;

  zn_xr_input_reset(self);

  wl_list_remove(&self->xr_input_listener.link);
  wl_signal_add(&session->events.xr_input, &self->xr_input_listener);
}

static void
zn_xr_input_handle_session_destroyed(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_xr_input *self =
      zn_container_of(listener, self, session_destroyed_listener);

  zn_xr_input_release_all(self, zn_xr_input_now_msec());

  // The session already dropped its signal's list head; our link points only
  // at itself (or at other detached listeners), so removing it is safe.
  wl_list_remove(&self->xr_input_listener.link);
  wl_list_init(&self->xr_input_listener.link);

  zn_xr_input_reset(self);
}

struct zn_xr_input *
zn_xr_input_create(void)
{
  struct zn_server *server = zn_server_get_singleton();
  struct zn_xr_input *self;

  self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    return NULL;
  }

  self->bar_hand = -1;
  zn_xr_input_reset(self);

  self->xr_input_listener.notify = zn_xr_input_handle_xr_input;
  wl_list_init(&self->xr_input_listener.link);

  self->session_created_listener.notify = zn_xr_input_handle_session_created;
  self->session_destroyed_listener.notify =
      zn_xr_input_handle_session_destroyed;
  zna_system_add_session_listeners(server->appearance_system,
      &self->session_created_listener, &self->session_destroyed_listener);

  return self;
}

void
zn_xr_input_destroy(struct zn_xr_input *self)
{
  wl_list_remove(&self->xr_input_listener.link);
  wl_list_remove(&self->session_created_listener.link);
  wl_list_remove(&self->session_destroyed_listener.link);
  free(self);
}
