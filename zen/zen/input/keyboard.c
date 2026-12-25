#include "zen/input/keyboard.h"

#include <linux/input-event-codes.h>
#include <wlr/types/wlr_virtual_keyboard_v1.h>

#include "zen/hook.h"

#include <wlr/types/wlr_seat.h>
#include <xkbcommon/xkbcommon.h>

#include "zen-common.h"
#include "zen/input/screen-reader.h"
#include "zen/input/shortcuts-inhibit.h"
#include "zen/input/text-input.h"
#include "zen/server.h"

static void
zn_keyboard_handle_modifiers(struct wl_listener *listener, void *data)
{
  struct zn_keyboard *self =
      zn_container_of(listener, self, modifiers_listener);
  struct wlr_input_device *wlr_input = self->input_device->wlr_input;
  struct wlr_seat *wlr_seat = self->input_device->seat->wlr_seat;
  struct zn_server *server = zn_server_get_singleton();
  UNUSED(data);

  if (!zn_keyboard_is_virtual(self)) {
    if (zn_access_keys_apply(self)) return;  // all this ran again just now
    if (!zn_input_manager_note_locks(
            server->input_manager, wlr_input->keyboard))
      return;
  }

  struct zn_text_input_relay *relay = server->input_manager->text_input_relay;
  if (relay == NULL ||
      !zn_input_method_take_modifiers(&relay->input_method, wlr_input)) {
    wlr_seat_set_keyboard(wlr_seat, wlr_input);
    wlr_seat_keyboard_notify_modifiers(
        wlr_seat, &wlr_input->keyboard->modifiers);
  }

  uint32_t modifiers = zn_keyboard_get_modifiers(self);
  wl_signal_emit(&server->input_manager->events.modifiers, &modifiers);
}

static void
zn_keyboard_handle_key(struct wl_listener *listener, void *data)
{
  struct zn_keyboard *self = zn_container_of(listener, self, key_listener);
  struct wlr_event_keyboard_key *event = data;
  struct zn_server *server = zn_server_get_singleton();
  struct wlr_input_device *wlr_input = self->input_device->wlr_input;
  struct wlr_seat *wlr_seat = self->input_device->seat->wlr_seat;
  struct zn_text_input_relay *relay = server->input_manager->text_input_relay;
  bool handled;

  bool virtual = zn_keyboard_is_virtual(self);

  zn_server_note_activity();
  if (!virtual && relay) zn_text_input_relay_note_key(relay);
  if (!virtual && zn_access_keys_hold_back(self, event)) {
    event->update_state = false;
    return;
  }
  bool again = virtual && relay &&  // it has passed here before
               zn_input_method_is_its_own(&relay->input_method, wlr_input);
  if (!again && zn_screen_reader_take_key(wlr_input->keyboard, event)) {
    self->super_tap_pending = false;
    return;
  }

  bool is_super = event->keycode == KEY_LEFTMETA ||
                  event->keycode == KEY_RIGHTMETA;
  if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
    self->super_tap_pending = is_super;
  } else if (is_super && self->super_tap_pending) {
    self->super_tap_pending = false;
    if ((virtual || !zn_access_keys_stick_super(self)) &&
        !server->screen_locked && !zn_shortcuts_inhibit_is_active())
      zn_hook_run("home-toggle", NULL);
  }

  if (event->state == WL_KEYBOARD_KEY_STATE_RELEASED)
    wl_signal_emit(
        &server->input_manager->events.key_released, &event->keycode);

  handled = zn_input_manager_bindings_notify_key(server->input_manager,
      event->time_msec, event->keycode, event->state, self);

  if (!handled && relay)
    handled =
        zn_input_method_take_key(&relay->input_method, wlr_input, event) ||
        zn_text_input_relay_take_key(relay, wlr_input->keyboard->xkb_state,
            event->keycode, event->state == WL_KEYBOARD_KEY_STATE_PRESSED);

  if (!handled) {
    wlr_seat_set_keyboard(wlr_seat, wlr_input);
    wlr_seat_keyboard_notify_key(
        wlr_seat, event->time_msec, event->keycode, event->state);
  }
  if (!virtual) zn_access_keys_stick(self, event);
}

bool
zn_keyboard_is_virtual(struct zn_keyboard *self)
{
  return wlr_input_device_get_virtual_keyboard(self->input_device->wlr_input) !=
         NULL;
}

uint32_t
zn_keyboard_get_modifiers(struct zn_keyboard *self)
{
  struct wlr_keyboard *keyboard = self->input_device->wlr_input->keyboard;
  uint32_t held = wlr_keyboard_get_modifiers(keyboard);
  for (int i = 0; i < WLR_MODIFIER_COUNT; i++) {  // wlroots leaves these out
    if (keyboard->mod_indexes[i] != XKB_MOD_INVALID &&
        (self->access.locked >> keyboard->mod_indexes[i] & 1))
      held |= 1u << i;
  }
  return held & ~(uint32_t)(WLR_MODIFIER_CAPS | WLR_MODIFIER_MOD2);
}

void
zn_keyboard_apply_settings(
    struct zn_keyboard *self, const struct zn_keyboard_settings *settings)
{
  struct wlr_keyboard *keyboard = self->input_device->wlr_input->keyboard;
  wlr_keyboard_set_repeat_info(
      keyboard, settings->repeat_rate, settings->repeat_delay);
  if (settings->keymap == NULL || zn_keyboard_is_virtual(self)) return;

  xkb_mod_mask_t locked = keyboard->modifiers.locked;
  if (keyboard->keymap != settings->keymap)
    wlr_keyboard_set_keymap(keyboard, settings->keymap);
  xkb_mod_mask_t num_lock =
      1u << xkb_keymap_mod_get_index(settings->keymap, XKB_MOD_NAME_NUM);
  locked = settings->num_lock ? locked | num_lock : locked & ~num_lock;
  wlr_keyboard_notify_modifiers(keyboard, keyboard->modifiers.depressed,
      keyboard->modifiers.latched, locked, settings->group);
  // with a new keymap apps start at the first layout
  struct wlr_seat *wlr_seat = self->input_device->seat->wlr_seat;
  if (wlr_seat_get_keyboard(wlr_seat) == keyboard)
    wlr_seat_keyboard_notify_modifiers(wlr_seat, &keyboard->modifiers);
}

struct zn_keyboard *
zn_keyboard_create(struct zn_input_device *input_device, struct zn_seat *seat)
{
  struct zn_keyboard *self;
  struct wlr_input_device *wlr_input = input_device->wlr_input;

  if (!zn_assert(wlr_input->type == WLR_INPUT_DEVICE_KEYBOARD,
          "Wrong type - expect: %d, actual: %d", WLR_INPUT_DEVICE_KEYBOARD,
          wlr_input->type)) {
    goto err;
  }

  self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    goto err;
  }

  self->input_device = input_device;
  zn_access_keys_init(self);

  struct zn_input_manager *manager = zn_server_get_singleton()->input_manager;
  if (manager) zn_keyboard_apply_settings(self, &manager->keyboard_settings);

  self->modifiers_listener.notify = zn_keyboard_handle_modifiers;
  wl_signal_add(
      &wlr_input->keyboard->events.modifiers, &self->modifiers_listener);

  self->key_listener.notify = zn_keyboard_handle_key;
  wl_signal_add(&wlr_input->keyboard->events.key, &self->key_listener);

  if (wlr_input->keyboard->keymap != NULL) {
    wlr_seat_set_keyboard(seat->wlr_seat, input_device->wlr_input);
  }

  return self;

err:
  return NULL;
}

void
zn_keyboard_destroy(struct zn_keyboard *self)
{
  struct wlr_seat *wlr_seat = self->input_device->seat->wlr_seat;
  struct wlr_keyboard *wlr_keyboard = self->input_device->wlr_input->keyboard;

  // Hand the seat back to another keyboard (e.g. the real one after voice
  // typing's virtual keyboard goes away) rather than leaving it with none.
  if (wlr_seat_get_keyboard(wlr_seat) == wlr_keyboard) {
    struct wlr_input_device *replacement = NULL;
    struct zn_input_device *device;
    wl_list_for_each (device, &self->input_device->seat->devices, link) {
      if (device != self->input_device &&
          device->wlr_input->type == WLR_INPUT_DEVICE_KEYBOARD &&
          device->wlr_input->keyboard->keymap != NULL) {
        replacement = device->wlr_input;
        break;
      }
    }
    wlr_seat_set_keyboard(wlr_seat, replacement);
  }

  zn_access_keys_fini(self);
  wl_list_remove(&self->key_listener.link);
  wl_list_remove(&self->modifiers_listener.link);
  free(self);
}
