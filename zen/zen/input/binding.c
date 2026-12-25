#include "zen/input/binding.h"

#include <wlr/types/wlr_keyboard.h>
#include <zen-common.h>

#include "zen/input/input-manager.h"
#include "zen/server.h"

#define LEVELS 4         // of a key: plain, with Shift, AltGr, or both
#define LETTERS 0x3ffffff  // a bit for each, a to z

/** The lowercase meaning of an evdev key. */
static xkb_keysym_t
zn_binding_keysym_of(struct xkb_keymap *keymap, uint32_t key,
    xkb_layout_index_t layout, xkb_level_index_t level)
{
  const xkb_keysym_t *syms;
  int count =
      xkb_keymap_key_get_syms_by_level(keymap, key + 8, layout, level, &syms);
  return count > 0 ? xkb_keysym_to_lower(syms[0]) : XKB_KEY_NoSymbol;
}

/** What each key means on a standard keyboard (the keys bindings name). */
static xkb_keysym_t
zn_binding_standard_keysym(uint32_t key)
{
  static struct xkb_keymap *standard = NULL;
  static bool tried = false;
  if (!tried) {
    tried = true;
    struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (context) {
      struct xkb_rule_names names = {.layout = "us"};
      standard = xkb_keymap_new_from_names(
          context, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);
      xkb_context_unref(context);
    }
  }
  return standard ? zn_binding_keysym_of(standard, key, 0, 0)
                  : XKB_KEY_NoSymbol;
}

/** The first evdev key, and one past the last, that a keymap has. */
static uint32_t
zn_binding_first_key(struct xkb_keymap *keymap)
{
  xkb_keycode_t code = xkb_keymap_min_keycode(keymap);
  return code > 8 ? code - 8 : 0;
}

static uint32_t
zn_binding_end_key(struct xkb_keymap *keymap)
{
  return xkb_keymap_max_keycode(keymap) - 7;
}

xkb_layout_index_t
zn_binding_find_latin(struct xkb_keymap *keymap, xkb_layout_index_t layout)
{
  uint32_t end = zn_binding_end_key(keymap);
  xkb_layout_index_t count = xkb_keymap_num_layouts(keymap);
  for (xkb_layout_index_t i = 0; i <= count; i++) {
    xkb_layout_index_t each = i == 0 ? layout : i - 1;
    uint32_t letters = 0;
    for (uint32_t key = zn_binding_first_key(keymap); key < end; key++) {
      xkb_keysym_t keysym = zn_binding_keysym_of(keymap, key, each, 0);
      if (keysym >= XKB_KEY_a && keysym <= XKB_KEY_z)
        letters |= 1u << (keysym - XKB_KEY_a);
    }
    if (letters == LETTERS) return each;
  }
  return XKB_LAYOUT_INVALID;
}

/** Whether that key is the one for a shortcut with this keysym: "1" is on its
 * key in France, too, where typing it takes Shift. */
static bool
zn_binding_is_key_for(struct xkb_keymap *keymap, xkb_layout_index_t layout,
    uint32_t key, xkb_keysym_t keysym)
{
  uint32_t end = zn_binding_end_key(keymap);
  for (xkb_level_index_t level = 0; level < LEVELS; level++) {
    if (zn_binding_keysym_of(keymap, key, layout, level) == keysym) return true;
    for (uint32_t other = zn_binding_first_key(keymap); other < end; other++) {
      if (zn_binding_keysym_of(keymap, other, layout, level) == keysym)
        return false;
    }
  }
  return false;
}

static bool
zn_binding_matches(
    struct zn_binding *self, struct wlr_keyboard *keyboard, uint32_t key)
{
  if (self->keysym == XKB_KEY_NoSymbol) return self->key == key;
  if (keyboard->keymap == NULL) return false;
  xkb_layout_index_t latin =
      zn_binding_find_latin(keyboard->keymap, keyboard->modifiers.group);
  return zn_binding_is_key_for(keyboard->keymap,
      latin == XKB_LAYOUT_INVALID ? keyboard->modifiers.group : latin, key,
      self->keysym);
}

bool
zn_binding_notify_key(struct zn_binding *self, uint32_t time_msec, uint32_t key,
    enum wl_keyboard_key_state state, struct zn_keyboard *keyboard)
{
  struct wlr_keyboard *wlr_keyboard =
      keyboard->input_device->wlr_input->keyboard;

  if (state == WL_KEYBOARD_KEY_STATE_RELEASED) {
    return false;
  }

  // Caps Lock and Num Lock being on doesn't make it another shortcut
  if (self->modifiers == zn_keyboard_get_modifiers(keyboard) &&
      zn_binding_matches(self, wlr_keyboard, key)) {
    self->handler(time_msec, key, self->data);
    return true;
  }

  return false;
}

struct zn_binding *
zn_binding_create(uint32_t key, uint32_t modifiers,
    zn_key_binding_handler_t handler, void *data)
{
  struct zn_binding *self;

  self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    goto err;
  }

  self->key = key;
  self->keysym = zn_binding_standard_keysym(key);
  self->modifiers = modifiers;
  self->handler = handler;
  self->data = data;
  wl_list_init(&self->link);

  return self;

err:
  return NULL;
}

struct zn_binding *
zn_binding_create_keysym(xkb_keysym_t keysym, uint32_t modifiers,
    zn_key_binding_handler_t handler, void *data)
{
  struct zn_binding *self = zn_binding_create(0, modifiers, handler, data);
  if (self) self->keysym = xkb_keysym_to_lower(keysym);
  return self;
}

void
zn_binding_destroy(struct zn_binding *self)
{
  wl_list_remove(&self->link);
  free(self);
}
