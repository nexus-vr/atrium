#pragma once

#include <linux/input-event-codes.h>
#include <stdbool.h>
#include <wayland-server-core.h>

struct wlr_event_keyboard_key;
struct wlr_input_device;
struct wlr_input_method_v2;
struct wlr_text_input_v3;

/**
 * An input method, such as IBus: a program that makes other text from keys, for
 * Chinese, Japanese, Korean and more. While a text box has the keyboard it gets
 * the keys and answers with text; its list of suggestions hangs below the text
 * cursor. Passwords are never for it, nor text that zen-type has ready.
 */
struct zn_input_method {
  bool wanted;  // one is chosen (control word "input-method"), not a layout
  struct wlr_input_method_v2 *program;   // nullable: none runs
  struct wlr_text_input_v3 *text_input;  // nullable: the box it works for
  bool keys[KEY_CNT];  // went down for it, so it gets them going up, too

  struct wl_listener new_program_listener;
  struct wl_listener commit_listener;
  struct wl_listener grab_listener;
  struct wl_listener new_popup_listener;
  struct wl_listener destroy_listener;
};

void zn_input_method_init(
    struct zn_input_method *self, struct wl_display *display);

/** The text box with the keyboard, its text or what is wanted has changed; NULL:
 * none that it may work for. */
void zn_input_method_update(
    struct zn_input_method *self, struct wlr_text_input_v3 *text_input);

/** True if it takes the key; what it doesn't want comes back from a virtual
 * keyboard. */
bool zn_input_method_take_key(struct zn_input_method *self,
    struct wlr_input_device *device, struct wlr_event_keyboard_key *event);

/** The same for Shift, Ctrl, ... */
bool zn_input_method_take_modifiers(
    struct zn_input_method *self, struct wlr_input_device *device);

/** Whether its answers come from this virtual keyboard. */
bool zn_input_method_is_its_own(
    struct zn_input_method *self, struct wlr_input_device *device);
