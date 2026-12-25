#pragma once

#include <wayland-server.h>

#include "zen/input/access-keys.h"
#include "zen/input/input-device.h"
#include "zen/input/seat.h"

/** How all keyboards type, as Settings has it. A virtual keyboard brings its
 * own keymap and only repeats like the others. */
struct zn_keyboard_settings {
  struct xkb_keymap *keymap;  // all the user's layouts in one
  char layouts[256], variants[256], options[512];  // it is made of ("us,de")
  uint32_t group;                                  // the layout in use
  bool num_lock;
  int32_t repeat_delay, repeat_rate;  // msec, times a second (0: none)
};

struct zn_keyboard {
  struct zn_input_device *input_device;

  // The Windows (Super) key was pressed with no other key: releasing it
  // without pressing another key opens or closes the launcher.
  bool super_tap_pending;

  struct zn_access_keys access;

  struct wl_listener key_listener;
  struct wl_listener modifiers_listener;
};

struct zn_keyboard *zn_keyboard_create(
    struct zn_input_device *input_device, struct zn_seat *seat);

/** One that a program made (zen-type, voice typing), not a keyboard of the PC. */
bool zn_keyboard_is_virtual(struct zn_keyboard *self);

/** What is held, or sticks (WLR_MODIFIER_*), without Caps Lock and Num Lock. */
uint32_t zn_keyboard_get_modifiers(struct zn_keyboard *self);

void zn_keyboard_apply_settings(
    struct zn_keyboard *self, const struct zn_keyboard_settings *settings);

void zn_keyboard_destroy(struct zn_keyboard *self);
