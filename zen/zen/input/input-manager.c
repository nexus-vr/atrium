#include "zen/input/input-manager.h"

#include <stdio.h>
#include <string.h>
#include <wayland-server.h>
#include <wlr/interfaces/wlr_input_device.h>
#include <wlr/interfaces/wlr_keyboard.h>
#include <wlr/types/wlr_input_device.h>

#include "zen-common.h"
#include "zen/hook.h"
#include "zen/input/binding.h"
#include "zen/input/input-device.h"
#include "zen/input/seat.h"
#include "zen/input/shortcuts-inhibit.h"
#include "zen/input/text-input.h"
#include "zen/server.h"

bool
zn_input_manager_bindings_notify_key(struct zn_input_manager *self,
    uint32_t time_msec, uint32_t key, enum wl_keyboard_key_state state,
    struct zn_keyboard *keyboard)
{
  struct zn_binding *binding, *tmp;
  struct zn_server *server = zn_server_get_singleton();

  // the lock screen gets every key
  if (server->screen_locked) return false;

  bool inhibited = zn_shortcuts_inhibit_is_active();
  wl_list_for_each_safe (binding, tmp, &self->key_binding_list, link) {
    if (zn_shortcuts_inhibit_skips(binding, inhibited)) continue;
    if (zn_binding_notify_key(binding, time_msec, key, state, keyboard)) {
      return true;
    }
  }

  return false;
}

struct zn_binding *
zn_input_manager_add_key_binding(struct zn_input_manager *self, uint32_t key,
    uint32_t modifiers, zn_key_binding_handler_t handler, void *data)
{
  struct zn_binding *binding;

  binding = zn_binding_create(key, modifiers, handler, data);
  if (binding == NULL) {
    zn_error("Failed to create a key binding");
    return NULL;
  }

  wl_list_insert(&self->key_binding_list, &binding->link);

  return binding;
}

struct zn_binding *
zn_input_manager_add_keysym_binding(struct zn_input_manager *self,
    xkb_keysym_t keysym, uint32_t modifiers, zn_key_binding_handler_t handler,
    void *data)
{
  struct zn_binding *binding =
      zn_binding_create_keysym(keysym, modifiers, handler, data);
  if (binding == NULL) {
    zn_error("Failed to create a key binding");
    return NULL;
  }
  wl_list_insert(&self->key_binding_list, &binding->link);
  return binding;
}

void
zn_input_manager_handle_new_wlr_input(
    struct zn_input_manager *self, struct wlr_input_device *wlr_input)
{
  struct zn_input_device *input_device =
      zn_input_device_create(self->seat, wlr_input);
  if (input_device == NULL) {
    zn_error("Failed to create zn_input_device");
    return;
  }

  // TODO: add multi seat support
}

static void
zn_input_manager_add_spare_keyboard(struct zn_input_manager *self)
{
  static const struct wlr_input_device_impl device_impl = {0};
  static const struct wlr_keyboard_impl keyboard_impl = {0};
  struct wlr_input_device *device = zalloc(sizeof *device);
  struct wlr_keyboard *keyboard = zalloc(sizeof *keyboard);
  if (device == NULL || keyboard == NULL) {
    zn_error("Failed to allocate memory");
    free(device);
    free(keyboard);
    return;
  }
  wlr_input_device_init(
      device, WLR_INPUT_DEVICE_KEYBOARD, &device_impl, "Atrium", 0, 0);
  wlr_keyboard_init(keyboard, &keyboard_impl);
  device->keyboard = keyboard;
  self->spare_keyboard = device;
  zn_input_manager_handle_new_wlr_input(self, device);
}

struct zn_input_manager *
zn_input_manager_create(struct wl_display *display)
{
  struct zn_input_manager *self;
  self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    goto err;
  }

  self->seat = zn_seat_create(display, ZEN_DEFAULT_SEAT);
  if (self->seat == NULL) {
    zn_error("Failed to create zn_seat");
    goto err_free;
  }

  wl_list_init(&self->key_binding_list);
  wl_signal_init(&self->events.modifiers);
  wl_signal_init(&self->events.key_released);

  self->keyboard_settings.repeat_delay = 500;  // GNOME's
  self->keyboard_settings.repeat_rate = 33;
  zn_input_manager_add_spare_keyboard(self);
  zn_input_manager_set_keymap(self, "", "", "", 0);
  wlr_seat_set_keyboard(self->seat->wlr_seat, self->spare_keyboard);

  return self;

err_free:
  free(self);

err:
  return NULL;
}

static struct xkb_keymap *
zn_input_manager_compile_keymap(
    const char *layouts, const char *variants, const char *options)
{
  struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
  if (context == NULL) return NULL;
  struct xkb_rule_names names = {
      .layout = layouts, .variant = variants, .options = options};
  struct xkb_keymap *keymap = xkb_keymap_new_from_names(
      context, layouts[0] ? &names : NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);
  xkb_context_unref(context);
  return keymap;
}

bool
zn_input_manager_set_keymap(struct zn_input_manager *self, const char *layouts,
    const char *variants, const char *options, uint32_t group)
{
  struct zn_keyboard_settings *settings = &self->keyboard_settings;
  if (settings->keymap == NULL || strcmp(settings->layouts, layouts) != 0 ||
      strcmp(settings->variants, variants) != 0 ||
      strcmp(settings->options, options) != 0) {
    struct xkb_keymap *keymap =
        zn_input_manager_compile_keymap(layouts, variants, options);
    if (keymap == NULL) {
      zn_warn("No keyboard layouts %s %s %s", layouts, variants, options);
      return false;
    }
    if (zn_binding_find_latin(keymap, 0) == XKB_LAYOUT_INVALID) {
      // only for shortcuts: apps look for the key of "c" when it's Ctrl+C
      char more[sizeof settings->layouts + 4];
      snprintf(more, sizeof more, "%s,us", layouts);
      struct xkb_keymap *with_latin =
          zn_input_manager_compile_keymap(more, variants, options);
      if (with_latin) {
        xkb_keymap_unref(keymap);
        keymap = with_latin;
      }
    }
    xkb_keymap_unref(settings->keymap);
    settings->keymap = keymap;
    snprintf(settings->layouts, sizeof settings->layouts, "%s", layouts);
    snprintf(settings->variants, sizeof settings->variants, "%s", variants);
    snprintf(settings->options, sizeof settings->options, "%s", options);
  }
  settings->group = group < xkb_keymap_num_layouts(settings->keymap) ? group : 0;
  zn_info("Keyboard layouts: %s %s %s, number %u in use", layouts, variants,
      options, settings->group);
  zn_input_manager_update_keyboards(self);
  return true;
}

void
zn_input_manager_update_keyboards(struct zn_input_manager *self)
{
  struct zn_input_device *device;
  self->updating_keyboards = true;
  wl_list_for_each (device, &self->seat->devices, link) {
    if (device->wlr_input->type == WLR_INPUT_DEVICE_KEYBOARD &&
        device->keyboard)
      zn_keyboard_apply_settings(device->keyboard, &self->keyboard_settings);
  }
  self->updating_keyboards = false;
}

bool
zn_input_manager_note_locks(
    struct zn_input_manager *self, struct wlr_keyboard *keyboard)
{
  if (self->updating_keyboards)
    return wlr_seat_get_keyboard(self->seat->wlr_seat) == keyboard;

  struct zn_keyboard_settings *settings = &self->keyboard_settings;
  uint32_t group = xkb_state_serialize_layout(
      keyboard->xkb_state, XKB_STATE_LAYOUT_LOCKED);
  bool num_lock = xkb_state_mod_name_is_active(keyboard->xkb_state,
                      XKB_MOD_NAME_NUM, XKB_STATE_MODS_LOCKED) > 0;
  bool other_layout = group != settings->group;
  if (!other_layout && num_lock == settings->num_lock) return true;

  char word[32];
  snprintf(word, sizeof word, other_layout ? "input-group:%u" : "num-lock:%u",
      other_layout ? group : num_lock);
  settings->group = group;
  settings->num_lock = num_lock;
  zn_input_manager_update_keyboards(self);
  zn_hook_run("shortcut", word);
  return true;
}

void
zn_input_manager_destroy(struct zn_input_manager *self)
{
  struct zn_binding *binding, *tmp;

  wl_list_for_each_safe (binding, tmp, &self->key_binding_list, link) {
    zn_binding_destroy(binding);
  }

  if (self->text_input_relay)
    zn_text_input_relay_destroy(self->text_input_relay);
  wlr_input_device_destroy(self->spare_keyboard);
  zn_seat_destroy(self->seat);
  xkb_keymap_unref(self->keyboard_settings.keymap);
  free(self);
}
