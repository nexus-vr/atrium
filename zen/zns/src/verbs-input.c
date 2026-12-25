#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/interfaces/wlr_keyboard.h>

#include "zen-common.h"
#include "zen/cursor.h"
#include "zen/input/access-keys.h"
#include "zen/input/click-assist.h"
#include "zen/input/device-settings.h"
#include "zen/input/input-manager.h"
#include "zen/input/made-up.h"
#include "zen/input/shortcuts-inhibit.h"
#include "zen/input/text-input.h"
#include "zen/ray.h"
#include "zen/server.h"
#include "zns/shell.h"
#include "zns/verbs.h"
#include "zns/view.h"

unsigned long
zn_text_input_window_id(struct zn_view *view)
{
  struct zn_server *server = zn_server_get_singleton();
  struct zns_view *each;
  if (view == NULL || server->shell == NULL) return 0;
  wl_list_for_each (each, &server->shell->view_list, link) {
    if (each->zn_view == view)  // as in window-list.c
      return (unsigned long)((uintptr_t)each >> 4) & 0xffffffUL;
  }
  return 0;
}

/**
 * key CODE 0|1: a key of a real keyboard goes down or up, only in tests
 * (what zen-type sends comes from a virtual one, which has its own keymap)
 */
static void
zns_verbs_key(struct zn_shell *shell, const char *arguments)
{
  UNUSED(shell);
  struct zn_server *server = zn_server_get_singleton();
  unsigned int code, down;
  if (!server->test_input || sscanf(arguments, "%u %u", &code, &down) != 2)
    return;
  struct wlr_event_keyboard_key event = {
      .time_msec = zn_server_now_msec(),
      .keycode = code,
      .update_state = true,
      .state = down ? WL_KEYBOARD_KEY_STATE_PRESSED
                    : WL_KEYBOARD_KEY_STATE_RELEASED,
  };
  wlr_keyboard_notify_key(
      server->input_manager->spare_keyboard->keyboard, &event);
}

/**
 * keymap LAYOUTS [VARIANTS] [OPTIONS] [NUMBER]: "us,de ,nodeadkeys
 * caps:ctrl_modifier 1" has both layouts and types in the second; - for none
 */
static void
zns_verbs_keymap(struct zn_shell *shell, const char *arguments)
{
  UNUSED(shell);
  char layouts[256] = "", variants[256] = "", options[512] = "";
  unsigned int number = 0;
  sscanf(arguments, "%255s %255s %511s %u", layouts, variants, options,
      &number);
  if (strcmp(variants, "-") == 0) variants[0] = '\0';
  if (strcmp(options, "-") == 0) options[0] = '\0';
  zn_input_manager_set_keymap(zn_server_get_singleton()->input_manager,
      layouts, variants, options, number);
}

/** repeat DELAY INTERVAL: of a key that is held, in msec; 0 0: it doesn't */
static void
zns_verbs_repeat(struct zn_shell *shell, const char *arguments)
{
  UNUSED(shell);
  int delay, interval;
  if (sscanf(arguments, "%d %d", &delay, &interval) != 2) return;
  struct zn_input_manager *manager = zn_server_get_singleton()->input_manager;
  manager->keyboard_settings.repeat_delay = delay > 0 ? delay : 0;
  manager->keyboard_settings.repeat_rate =
      interval > 0 ? (1000 + interval / 2) / interval : 0;
  zn_input_manager_update_keyboards(manager);
}

/** numlock 0|1 */
static void
zns_verbs_numlock(struct zn_shell *shell, const char *arguments)
{
  UNUSED(shell);
  struct zn_input_manager *manager = zn_server_get_singleton()->input_manager;
  manager->keyboard_settings.num_lock = atoi(arguments);
  zn_input_manager_update_keyboards(manager);
}

/**
 * What Settings > Accessibility > Typing has; times in msec, 0: off
 *   keys sticky 0|1 ENDS_WITH_TWO_KEYS BEEP
 *   keys slow DELAY BEEP_PRESSED BEEP_ACCEPTED BEEP_REFUSED
 *   keys bounce DELAY BEEP_REFUSED
 *   keys mouse PIXELS_A_SECOND ACCELERATION DELAY
 *   keys shift 0|1    five times Shift: sticky keys; held for 8 s: slow keys
 */
static void
zns_verbs_keys(struct zn_shell *shell, const char *arguments)
{
  UNUSED(shell);
  struct zn_access_settings *settings = zn_access_keys_get_settings();
  char what[16] = "";
  unsigned int a[4] = {0};
  sscanf(arguments, "%15s %u %u %u %u", what, &a[0], &a[1], &a[2], &a[3]);
  if (strcmp(what, "sticky") == 0) {
    settings->sticky = a[0];
    settings->sticky_ends = a[1];
    settings->beep.sticky = a[2];
  } else if (strcmp(what, "slow") == 0) {
    settings->slow_msec = a[0];
    settings->beep.slow_pressed = a[1];
    settings->beep.slow_accepted = a[2];
    settings->beep.slow_refused = a[3];
  } else if (strcmp(what, "bounce") == 0) {
    settings->bounce_msec = a[0];
    settings->beep.bounce = a[1];
  } else if (strcmp(what, "mouse") == 0) {
    settings->mouse_speed = a[0];
    settings->mouse_accel_msec = a[1];
    settings->mouse_wait_msec = a[2];
  } else if (strcmp(what, "shift") == 0) {
    settings->by_shift = a[0];
  }
  zn_access_keys_settings_changed();
}

/**
 * dwell MSEC PIXELS RIGHT_MSEC: holding still for so long is a click (moves of
 *   so few pixels don't count), holding the trigger a right click; 0: neither
 * dwell next click|double|right|drag: what holding still does the next time
 */
static void
zns_verbs_dwell(struct zn_shell *shell, const char *arguments)
{
  UNUSED(shell);
  static const char *const clicks[] = {"click", "double", "right", "drag"};
  struct zn_click_assist_settings settings = {0};
  unsigned int pixels = 0;
  char click[16];
  if (sscanf(arguments, "next %15s", click) == 1) {
    for (int i = 0; i < 4; i++)
      if (strcmp(click, clicks[i]) == 0) zn_click_assist_set_next(i);
    return;
  }
  sscanf(arguments, "%u %u %u", &settings.still_msec, &pixels,
      &settings.held_msec);
  settings.still_distance = 0.002f * (float)pixels;  // a hand is never as still
  zn_click_assist_set(&settings);                    // as a mouse
}

/** device mouse|touchpad KEY VALUE: as in GNOME's settings (device-settings.h) */
static void
zns_verbs_device(struct zn_shell *shell, const char *arguments)
{
  UNUSED(shell);
  char kind[16] = "", key[32] = "", value[32] = "";
  struct zn_input_device *device;
  sscanf(arguments, "%15s %31s %31s", kind, key, value);
  if (!zn_device_settings_set(kind, key, value)) {
    zn_warn("No such device setting: %s", arguments);
    return;
  }
  wl_list_for_each (device,
      &zn_server_get_singleton()->input_manager->seat->devices, link)
    zn_device_settings_apply(device->wlr_input);
}

/** made-up ...: a touchpad, touchscreen or drawing tablet (made-up.h) */
static void
zns_verbs_made_up(struct zn_shell *shell, const char *arguments)
{
  UNUSED(shell);
  zn_made_up_device_do(arguments);
}

/** all-keys WINDOW 0|1: it may have the desktop's shortcuts, too, or not */
static void
zns_verbs_all_keys(struct zn_shell *shell, const char *arguments)
{
  UNUSED(shell);
  unsigned long window_id;
  int allow;
  if (sscanf(arguments, "%lu %d", &window_id, &allow) == 2)
    zn_shortcuts_inhibit_allow(window_id, allow);
}

/** input-method 0|1: one is chosen instead of a keyboard layout */
static void
zns_verbs_input_method(struct zn_shell *shell, const char *arguments)
{
  UNUSED(shell);
  struct zn_text_input_relay *relay =
      zn_server_get_singleton()->input_manager->text_input_relay;
  if (relay == NULL) return;
  relay->input_method.wanted = arguments[0] == '1';
  zn_text_input_relay_tell_input_method(relay);
}

/** pointer THEME SIZE */
static void
zns_verbs_pointer(struct zn_shell *shell, const char *arguments)
{
  UNUSED(shell);
  char theme[128];
  const char *size = strrchr(arguments, ' ');  // a theme's name can have spaces
  if (size == NULL || atoi(size) < 1) return;
  snprintf(theme, sizeof theme, "%.*s", (int)(size - arguments), arguments);
  zn_cursor_set_theme(zn_server_get_singleton()->scene->cursor, theme,
      (uint32_t)atoi(size));
}

/** input: writes how things stand to zen-input.json, for tests */
static void
zns_verbs_input_state(struct zn_shell *shell, const char *arguments)
{
  UNUSED(shell);
  UNUSED(arguments);
  struct zn_scene *scene = zn_server_get_singleton()->scene;
  struct zn_cursor *cursor = scene->cursor;
  struct zn_ray_picture *sign = &scene->ray->sign, *drag = &scene->ray->drag;
  const char *theme = cursor->xcursor_manager->name;
  struct zn_input_manager *manager = zn_server_get_singleton()->input_manager;
  struct zn_keyboard_settings *keys = &manager->keyboard_settings;

  const char *runtime = getenv("XDG_RUNTIME_DIR");
  char path[512], tmp[520];
  snprintf(path, sizeof path, "%s/zen-input.json", runtime ? runtime : "");
  snprintf(tmp, sizeof tmp, "%s.tmp", path);
  FILE *file = fopen(tmp, "w");
  if (file == NULL) return;
  fprintf(file, "{\"pointer\": \"%s\", \"theme\": \"%s\", \"size\": %u",
      zn_cursor_get_shape(cursor), theme ? theme : "",
      cursor->xcursor_manager->size);
  if (sign->texture)
    fprintf(file, ", \"sign\": [%d, %d]", sign->width, sign->height);
  if (drag->texture)
    fprintf(file, ", \"drag\": [%d, %d, %d, %d]", drag->x, drag->y,
        drag->width, drag->height);
  fprintf(file,
      ", \"keymap\": [\"%s\", \"%s\", \"%s\", %u], \"num_lock\": %s, "
      "\"repeat\": [%d, %d]",
      keys->layouts, keys->variants, keys->options, keys->group,
      keys->num_lock ? "true" : "false", keys->repeat_delay, keys->repeat_rate);
  fputs("}\n", file);
  fclose(file);
  rename(tmp, path);
}

/** Control words about keyboard, mouse and controllers. */
const struct zns_verb zns_verbs_input[] = {
    {"all-keys", zns_verbs_all_keys, true},
    {"keymap", zns_verbs_keymap, true},
    {"repeat", zns_verbs_repeat, true},
    {"numlock", zns_verbs_numlock, true},
    {"key", zns_verbs_key, true},
    {"keys", zns_verbs_keys, true},
    {"device", zns_verbs_device, true},
    {"dwell", zns_verbs_dwell, true},
    {"input-method", zns_verbs_input_method, true},
    {"made-up", zns_verbs_made_up, true},
    {"pointer", zns_verbs_pointer, true},
    {"input", zns_verbs_input_state, true},
    {0},
};
