#pragma once

#include <wayland-server.h>
#include <wlr/types/wlr_input_device.h>

#include "zen/input/binding.h"
#include "zen/input/input-device.h"
#include "zen/input/keyboard.h"

struct zn_text_input_relay;

struct zn_input_manager {
  struct zn_seat *seat;
  // a keyboard that is always there and has no keys: apps get a keymap from
  // it when none is plugged in (Chrome crashes at the first key without)
  struct wlr_input_device *spare_keyboard;
  struct zn_text_input_relay *text_input_relay;  // nullable
  struct wl_list key_binding_list;  // zn_binding::link
  struct zn_keyboard_settings keyboard_settings;
  bool updating_keyboards;

  struct {
    // the keyboard's held modifiers changed (uint32_t *, WLR_MODIFIER_*):
    // e.g. Alt let go ends an Alt+Tab switch
    struct wl_signal modifiers;
    struct wl_signal key_released;  // (uint32_t *) keycode: ends a shortcut
  } events;
};

/**
 * @return true if the key event is handled as the key binding
 */
bool zn_input_manager_bindings_notify_key(struct zn_input_manager *self,
    uint32_t time_msec, uint32_t key, enum wl_keyboard_key_state state,
    struct zn_keyboard *keyboard);

/**
 * @return NULL if failed
 */
struct zn_binding *zn_input_manager_add_key_binding(
    struct zn_input_manager *self, uint32_t key, uint32_t modifiers,
    zn_key_binding_handler_t handler, void *data);

/** Bound to a keysym (unshifted, lowercase); see zn_binding_create_keysym. */
struct zn_binding *zn_input_manager_add_keysym_binding(
    struct zn_input_manager *self, xkb_keysym_t keysym, uint32_t modifiers,
    zn_key_binding_handler_t handler, void *data);

void zn_input_manager_handle_new_wlr_input(
    struct zn_input_manager *self, struct wlr_input_device *wlr_input);

struct zn_input_manager *zn_input_manager_create(struct wl_display *display);

/**
 * Every keyboard (those plugged in later too) types in these layouts ("us,de",
 * their variants ",nodeadkeys", options such as "caps:ctrl_modifier"), now in
 * the one with that number. False, and nothing changes, if one doesn't exist.
 */
bool zn_input_manager_set_keymap(struct zn_input_manager *self,
    const char *layouts, const char *variants, const char *options,
    uint32_t group);

/** Brings all keyboards in line with keyboard_settings after a change. */
void zn_input_manager_update_keyboards(struct zn_input_manager *self);

/**
 * A key of this keyboard may have switched Num Lock or the layout: the others
 * follow, and the desktop service hears of it. False if it is one of those
 * others, which no app needs to know about.
 */
bool zn_input_manager_note_locks(
    struct zn_input_manager *self, struct wlr_keyboard *keyboard);

void zn_input_manager_destroy(struct zn_input_manager *self);
