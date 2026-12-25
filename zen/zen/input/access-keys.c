#include "zen/input/access-keys.h"

#include <linux/input-event-codes.h>
#include <math.h>
#include <stdlib.h>
#include <wlr/interfaces/wlr_keyboard.h>

#include "zen-common.h"
#include "zen/hook.h"
#include "zen/input/input-manager.h"
#include "zen/input/keyboard.h"
#include "zen/input/pointer.h"
#include "zen/server.h"

#define SHIFTS 5                // switch sticky keys
#define SHIFT_PAUSE_MSEC 15000  // at most, between two of them
#define SHIFT_HOLD_MSEC 8000    // switches slow keys
#define MOUSE_STEP_MSEC 10

static struct zn_access_settings settings;

struct zn_access_settings *
zn_access_keys_get_settings(void)
{
  return &settings;
}

static struct wl_event_loop *
zn_access_keys_get_loop(void)
{
  return wl_display_get_event_loop(zn_server_get_singleton()->display);
}

static void
zn_access_keys_beep(bool wanted)
{
  if (wanted) zn_hook_run("bell", NULL);
}

/* --- mouse keys ------------------------------------------------------------ */

static struct {
  uint32_t button;  // the keypad's 5 clicks it
  bool pressed;     // 0 holds it, until the point
  uint32_t key;     // moves the pointer; 0: none does
  int x, y;
  uint32_t since_msec;  // it goes on moving
  struct wl_event_source *timer;
} mouse = {.button = BTN_LEFT};

static const struct {
  uint32_t key;
  int x, y;
} mouse_moves[] = {
    {KEY_KP7, -1, -1}, {KEY_KP8, 0, -1}, {KEY_KP9, 1, -1},  //
    {KEY_KP4, -1, 0}, {KEY_KP6, 1, 0},                      //
    {KEY_KP1, -1, 1}, {KEY_KP2, 0, 1}, {KEY_KP3, 1, 1},     //
};

static void
zn_mouse_keys_press(bool pressed)
{
  if (mouse.pressed == pressed) return;
  mouse.pressed = pressed;
  zn_pointer_button(mouse.button,
      pressed ? WLR_BUTTON_PRESSED : WLR_BUTTON_RELEASED,
      (uint32_t)zn_server_now_msec());
  zn_pointer_frame();
}

static void
zn_mouse_keys_click(void)
{
  zn_mouse_keys_press(true);
  zn_mouse_keys_press(false);
}

static int
zn_mouse_keys_step(void *data)
{
  UNUSED(data);
  uint32_t now = (uint32_t)zn_server_now_msec();
  double part = (now - mouse.since_msec + MOUSE_STEP_MSEC) /
                fmax(settings.mouse_accel_msec, 1);
  double pixels =
      settings.mouse_speed * fmin(part, 1) * MOUSE_STEP_MSEC / 1000.0;
  zn_pointer_move(mouse.x * pixels, mouse.y * pixels, now);
  zn_pointer_frame();
  wl_event_source_timer_update(mouse.timer, MOUSE_STEP_MSEC);
  return 0;
}

static void
zn_mouse_keys_stop(void)
{
  mouse.key = 0;
  if (mouse.timer) wl_event_source_timer_update(mouse.timer, 0);
}

static void
zn_mouse_keys_start(uint32_t key, int x, int y)
{
  uint32_t now = (uint32_t)zn_server_now_msec();
  mouse.key = key;
  mouse.x = x;
  mouse.y = y;
  mouse.since_msec = now + settings.mouse_wait_msec;
  zn_pointer_move(x, y, now);  // one pixel for each press, to aim well
  zn_pointer_frame();
  if (mouse.timer == NULL)
    mouse.timer = wl_event_loop_add_timer(
        zn_access_keys_get_loop(), zn_mouse_keys_step, NULL);
  wl_event_source_timer_update(
      mouse.timer, (int)settings.mouse_wait_msec + MOUSE_STEP_MSEC);
}

/** @return false if the key has nothing to do with it */
static bool
zn_mouse_keys_take(uint32_t key)
{
  if (settings.mouse_speed == 0 ||
      zn_server_get_singleton()->input_manager->keyboard_settings.num_lock)
    return false;

  zn_mouse_keys_stop();
  switch (key) {
    case KEY_KPSLASH:
    case KEY_KPASTERISK:
    case KEY_KPMINUS:
      zn_mouse_keys_press(false);
      mouse.button = key == KEY_KPSLASH      ? BTN_LEFT
                     : key == KEY_KPASTERISK ? BTN_MIDDLE
                                             : BTN_RIGHT;
      return true;
    case KEY_KPPLUS:
      zn_mouse_keys_click();
      // fall through
    case KEY_KP5:
      zn_mouse_keys_click();
      return true;
    case KEY_KP0:
    case KEY_KPDOT:
      zn_mouse_keys_press(key == KEY_KP0);
      return true;
  }
  for (size_t i = 0; i < sizeof mouse_moves / sizeof mouse_moves[0]; i++) {
    if (mouse_moves[i].key != key) continue;
    zn_mouse_keys_start(key, mouse_moves[i].x, mouse_moves[i].y);
    return true;
  }
  return false;
}

/* --- keys that don't count, or not yet ------------------------------------- */

struct zn_held_back_key {
  struct zn_keyboard *keyboard;
  uint32_t key;
  struct wl_event_source *timer;  // when it counts; NULL: never
  struct wl_list link;
};

static void
zn_held_back_key_destroy(struct zn_held_back_key *self)
{
  if (self->timer) wl_event_source_remove(self->timer);
  wl_list_remove(&self->link);
  free(self);
}

/** A slow key has been held long enough. */
static int
zn_held_back_key_accept(void *data)
{
  struct zn_held_back_key *self = data;
  struct zn_keyboard *keyboard = self->keyboard;
  struct wlr_event_keyboard_key event = {
      .time_msec = (uint32_t)zn_server_now_msec(),
      .keycode = self->key,
      .update_state = true,
      .state = WL_KEYBOARD_KEY_STATE_PRESSED,
  };
  zn_held_back_key_destroy(self);
  zn_access_keys_beep(settings.beep.slow_accepted);
  keyboard->access.accepting = true;
  wlr_keyboard_notify_key(keyboard->input_device->wlr_input->keyboard, &event);
  keyboard->access.accepting = false;
  return 0;
}

static bool
zn_access_keys_refuse(
    struct zn_keyboard *keyboard, uint32_t key, uint32_t until_msec)
{
  struct zn_held_back_key *self = zalloc(sizeof *self);
  if (self == NULL) return false;
  self->keyboard = keyboard;
  self->key = key;
  if (until_msec > 0) {
    self->timer = wl_event_loop_add_timer(
        zn_access_keys_get_loop(), zn_held_back_key_accept, self);
    wl_event_source_timer_update(self->timer, (int)until_msec);
  }
  wl_list_insert(&keyboard->access.held_back, &self->link);
  return true;
}

/** @return true if apps have never heard that this key was down */
static bool
zn_access_keys_release(struct zn_keyboard *keyboard, uint32_t key)
{
  struct zn_held_back_key *each;
  wl_list_for_each (each, &keyboard->access.held_back, link) {
    if (each->key != key) continue;
    zn_access_keys_beep(each->timer && settings.beep.slow_refused);
    zn_held_back_key_destroy(each);
    return true;
  }
  return false;
}

/* --- switched on and off with Shift ---------------------------------------- */

static int
zn_access_keys_handle_shift_held(void *data)
{
  struct zn_keyboard *keyboard = data;
  keyboard->access.shift_count = 0;
  zn_hook_run("shortcut", "a11y-keys:slow");
  return 0;
}

static void
zn_access_keys_note_shift(
    struct zn_keyboard *keyboard, struct wlr_event_keyboard_key *event)
{
  struct zn_access_keys *self = &keyboard->access;
  bool pressed = event->state == WL_KEYBOARD_KEY_STATE_PRESSED;
  if (self->shift_timer) wl_event_source_timer_update(self->shift_timer, 0);
  if (!settings.by_shift ||
      (event->keycode != KEY_LEFTSHIFT && event->keycode != KEY_RIGHTSHIFT)) {
    if (pressed) self->shift_count = 0;
    return;
  }

  if (pressed) {
    if (event->time_msec - self->shift_msec > SHIFT_PAUSE_MSEC)
      self->shift_count = 0;
    self->shift_count++;
    self->shift_msec = event->time_msec;
    if (self->shift_timer == NULL)
      self->shift_timer = wl_event_loop_add_timer(zn_access_keys_get_loop(),
          zn_access_keys_handle_shift_held, keyboard);
    wl_event_source_timer_update(self->shift_timer, SHIFT_HOLD_MSEC);
  } else if (self->shift_count >= SHIFTS) {
    self->shift_count = 0;
    zn_hook_run("shortcut", "a11y-keys:sticky");
  }
}

bool
zn_access_keys_hold_back(
    struct zn_keyboard *keyboard, struct wlr_event_keyboard_key *event)
{
  struct zn_access_keys *self = &keyboard->access;
  uint32_t key = event->keycode;
  if (self->accepting) return false;
  zn_access_keys_note_shift(keyboard, event);

  if (event->state == WL_KEYBOARD_KEY_STATE_RELEASED) {
    self->released_key = key;
    self->released_msec = event->time_msec;
    if (mouse.key == key) zn_mouse_keys_stop();
    return zn_access_keys_release(keyboard, key);
  }

  if (zn_mouse_keys_take(key)) return zn_access_keys_refuse(keyboard, key, 0);
  if (settings.bounce_msec > 0 && self->released_key == key &&
      event->time_msec - self->released_msec < settings.bounce_msec) {
    zn_access_keys_beep(settings.beep.bounce);
    return zn_access_keys_refuse(keyboard, key, 0);
  }
  if (settings.slow_msec > 0) {
    zn_access_keys_beep(settings.beep.slow_pressed);
    return zn_access_keys_refuse(keyboard, key, settings.slow_msec);
  }
  return false;
}

/* --- sticky keys ----------------------------------------------------------- */

static xkb_mod_mask_t
zn_access_keys_get_mask(struct wlr_keyboard *keyboard, const char *name)
{
  xkb_mod_index_t index = xkb_keymap_mod_get_index(keyboard->keymap, name);
  return index == XKB_MOD_INVALID ? 0 : 1u << index;
}

/** Caps Lock and Num Lock stay by themselves. */
static xkb_mod_mask_t
zn_access_keys_get_stickable(struct wlr_keyboard *keyboard)
{
  return ~(zn_access_keys_get_mask(keyboard, XKB_MOD_NAME_CAPS) |
           zn_access_keys_get_mask(keyboard, XKB_MOD_NAME_NUM));
}

/** Shift for a Shift key, Ctrl for Ctrl, ...; 0 for all that type. */
static xkb_mod_mask_t
zn_access_keys_get_modifiers_of(struct wlr_keyboard *keyboard, uint32_t key)
{
  struct xkb_state *state = xkb_state_new(keyboard->keymap);
  if (state == NULL) return 0;
  xkb_state_update_mask(state, 0, 0, 0, 0, 0, keyboard->modifiers.group);
  xkb_state_update_key(state, key + 8, XKB_KEY_DOWN);
  xkb_mod_mask_t mask =
      xkb_state_serialize_mods(state, XKB_STATE_MODS_DEPRESSED);
  xkb_state_unref(state);
  return mask & zn_access_keys_get_stickable(keyboard);
}

void
zn_access_keys_stick(
    struct zn_keyboard *keyboard, struct wlr_event_keyboard_key *event)
{
  struct zn_access_keys *self = &keyboard->access;
  struct wlr_keyboard *wlr_keyboard =
      keyboard->input_device->wlr_input->keyboard;
  if (!settings.sticky || wlr_keyboard->keymap == NULL) return;

  xkb_mod_mask_t mask =
      zn_access_keys_get_modifiers_of(wlr_keyboard, event->keycode);
  if (event->state == WL_KEYBOARD_KEY_STATE_RELEASED) {
    if (mask != 0) return;
    self->latched = 0;  // that was the next key
    zn_access_keys_apply(keyboard);
    return;
  }
  if (mask == 0) return;

  // applied when the keyboard has noted this key itself, right after this
  if (settings.sticky_ends && (wlr_keyboard->modifiers.depressed &
                                  zn_access_keys_get_stickable(wlr_keyboard))) {
    self->latched = self->locked = 0;
    zn_hook_run("shortcut", "a11y-keys:sticky");
    return;
  }
  if (self->locked & mask) {
    self->locked &= ~mask;
  } else if (self->latched & mask) {
    self->latched &= ~mask;
    self->locked |= mask;
  } else {
    self->latched |= mask;
  }
  zn_access_keys_beep(settings.beep.sticky);
}

bool
zn_access_keys_stick_super(struct zn_keyboard *keyboard)
{
  struct zn_access_keys *self = &keyboard->access;
  if (!settings.sticky) return false;
  xkb_mod_mask_t super = zn_access_keys_get_mask(
      keyboard->input_device->wlr_input->keyboard, XKB_MOD_NAME_LOGO);
  if ((self->locked & super) == 0) return true;
  self->locked &= ~super;
  zn_access_keys_apply(keyboard);
  return false;
}

bool
zn_access_keys_apply(struct zn_keyboard *keyboard)
{
  struct zn_access_keys *self = &keyboard->access;
  struct wlr_keyboard *wlr_keyboard =
      keyboard->input_device->wlr_input->keyboard;
  struct wlr_keyboard_modifiers *now = &wlr_keyboard->modifiers;
  xkb_mod_mask_t latched = (now->latched & ~self->set_latched) | self->latched;
  xkb_mod_mask_t locked = (now->locked & ~self->set_locked) | self->locked;
  self->set_latched = self->latched;
  self->set_locked = self->locked;
  if (latched == now->latched && locked == now->locked) return false;
  wlr_keyboard_notify_modifiers(
      wlr_keyboard, now->depressed, latched, locked, now->group);
  return true;
}

/* --------------------------------------------------------------------------- */

void
zn_access_keys_settings_changed(void)
{
  struct zn_input_device *device;
  if (settings.mouse_speed == 0) {
    zn_mouse_keys_stop();
    zn_mouse_keys_press(false);
  }
  wl_list_for_each (device,
      &zn_server_get_singleton()->input_manager->seat->devices, link) {
    if (device->wlr_input->type != WLR_INPUT_DEVICE_KEYBOARD ||
        device->keyboard == NULL || settings.sticky)
      continue;
    device->keyboard->access.latched = device->keyboard->access.locked = 0;
    zn_access_keys_apply(device->keyboard);
  }
}

void
zn_access_keys_init(struct zn_keyboard *keyboard)
{
  wl_list_init(&keyboard->access.held_back);
}

void
zn_access_keys_fini(struct zn_keyboard *keyboard)
{
  struct zn_held_back_key *each, *tmp;
  wl_list_for_each_safe (each, tmp, &keyboard->access.held_back, link) {
    if (each->key == mouse.key) zn_mouse_keys_stop();
    zn_held_back_key_destroy(each);
  }
  if (keyboard->access.shift_timer)
    wl_event_source_remove(keyboard->access.shift_timer);
}
