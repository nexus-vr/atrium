#pragma once

#include <wayland-server.h>
#include <xkbcommon/xkbcommon.h>

struct zn_input_manager;
struct zn_keyboard;

typedef void (*zn_key_binding_handler_t)(
    uint32_t time_msec, uint32_t key, void *data);

struct zn_binding {
  uint32_t key;  // evdev code, on a standard (us) keyboard
  // what that key means (lowercase, unshifted): bindings match on this, so
  // a keyboard with its own keymap (zen-type, voice typing: a made-up code
  // per character) can't set one off by chance. NoSymbol: match the code
  xkb_keysym_t keysym;
  uint32_t modifiers;
  zn_key_binding_handler_t handler;
  void *data;
  struct wl_list link;  // zn_input_manager::key_binding_list
};

/**
 * The layout shortcuts go by: this one, or if it has no Latin letters (Russian,
 * Greek) the first that does; XKB_LAYOUT_INVALID if none has.
 */
xkb_layout_index_t zn_binding_find_latin(
    struct xkb_keymap *keymap, xkb_layout_index_t layout);

/**
 * @return true if the key event is handled
 */
bool zn_binding_notify_key(struct zn_binding *self, uint32_t time_msec,
    uint32_t key, enum wl_keyboard_key_state state,
    struct zn_keyboard *keyboard);

struct zn_binding *zn_binding_create(uint32_t key, uint32_t modifiers,
    zn_key_binding_handler_t handler, void *data);

/** Bound to what a key means (unshifted, lowercase), wherever it is. */
struct zn_binding *zn_binding_create_keysym(xkb_keysym_t keysym,
    uint32_t modifiers, zn_key_binding_handler_t handler, void *data);

void zn_binding_destroy(struct zn_binding *self);
