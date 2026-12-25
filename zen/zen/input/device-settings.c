#include "zen/input/device-settings.h"

#include <libinput.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/backend/libinput.h>

enum { MOUSE, TOUCHPAD, KINDS };

struct value {
  const char *name;
  int number;
};

#define ON_OFF {{"0", 0}, {"1", 1}}

/** A setting that is one of a few, and how libinput wants it. */
struct choice {
  const char *key;
  struct value values[4];
  void (*set)(struct libinput_device *device, int number);
};

static void
set_natural_scroll(struct libinput_device *device, int on)
{
  libinput_device_config_scroll_set_natural_scroll_enabled(device, on);
}

static void
set_left_handed(struct libinput_device *device, int on)
{
  libinput_device_config_left_handed_set(device, on);
}

static void
set_middle_emulation(struct libinput_device *device, int on)
{
  libinput_device_config_middle_emulation_set_enabled(
      device, on ? LIBINPUT_CONFIG_MIDDLE_EMULATION_ENABLED
                 : LIBINPUT_CONFIG_MIDDLE_EMULATION_DISABLED);
}

static void
set_tap(struct libinput_device *device, int on)
{
  libinput_device_config_tap_set_enabled(
      device, on ? LIBINPUT_CONFIG_TAP_ENABLED : LIBINPUT_CONFIG_TAP_DISABLED);
}

static void
set_tap_drag(struct libinput_device *device, int on)
{
  libinput_device_config_tap_set_drag_enabled(device,
      on ? LIBINPUT_CONFIG_DRAG_ENABLED : LIBINPUT_CONFIG_DRAG_DISABLED);
}

static void
set_tap_drag_lock(struct libinput_device *device, int on)
{
  libinput_device_config_tap_set_drag_lock_enabled(
      device, on ? LIBINPUT_CONFIG_DRAG_LOCK_ENABLED
                 : LIBINPUT_CONFIG_DRAG_LOCK_DISABLED);
}

static void
set_while_typing(struct libinput_device *device, int on)
{
  libinput_device_config_dwt_set_enabled(
      device, on ? LIBINPUT_CONFIG_DWT_ENABLED : LIBINPUT_CONFIG_DWT_DISABLED);
}

/** -1: as the device comes. */
static void
set_accel_profile(struct libinput_device *device, int profile)
{
  libinput_device_config_accel_set_profile(device,
      profile >= 0
          ? (enum libinput_config_accel_profile)profile
          : libinput_device_config_accel_get_default_profile(device));
}

static void
set_tap_buttons(struct libinput_device *device, int map)
{
  libinput_device_config_tap_set_button_map(
      device, map >= 0 ? (enum libinput_config_tap_button_map)map
                       : libinput_device_config_tap_get_default_button_map(
                             device));
}

static void
set_click_method(struct libinput_device *device, int method)
{
  libinput_device_config_click_set_method(
      device, method >= 0
                  ? (enum libinput_config_click_method)method
                  : libinput_device_config_click_get_default_method(device));
}

static void
set_scroll_method(struct libinput_device *device, int method)
{
  libinput_device_config_scroll_set_method(
      device, (enum libinput_config_scroll_method)method);
}

static void
set_send_events(struct libinput_device *device, int mode)
{
  libinput_device_config_send_events_set_mode(device, (uint32_t)mode);
}

static const struct choice choices[] = {
    {"natural-scroll", ON_OFF, set_natural_scroll},
    {"left-handed", ON_OFF, set_left_handed},
    {"middle-click-emulation", ON_OFF, set_middle_emulation},
    {"tap-to-click", ON_OFF, set_tap},
    {"tap-and-drag", ON_OFF, set_tap_drag},
    {"tap-and-drag-lock", ON_OFF, set_tap_drag_lock},
    {"disable-while-typing", ON_OFF, set_while_typing},
    {"accel-profile",
        {{"default", -1}, {"flat", LIBINPUT_CONFIG_ACCEL_PROFILE_FLAT},
            {"adaptive", LIBINPUT_CONFIG_ACCEL_PROFILE_ADAPTIVE}},
        set_accel_profile},
    {"tap-button-map",
        {{"default", -1}, {"lrm", LIBINPUT_CONFIG_TAP_MAP_LRM},
            {"lmr", LIBINPUT_CONFIG_TAP_MAP_LMR}},
        set_tap_buttons},
    {"click-method",
        {{"default", -1}, {"none", LIBINPUT_CONFIG_CLICK_METHOD_NONE},
            {"areas", LIBINPUT_CONFIG_CLICK_METHOD_BUTTON_AREAS},
            {"fingers", LIBINPUT_CONFIG_CLICK_METHOD_CLICKFINGER}},
        set_click_method},
    {"scroll-method",
        {{"none", LIBINPUT_CONFIG_SCROLL_NO_SCROLL},
            {"two-finger", LIBINPUT_CONFIG_SCROLL_2FG},
            {"edge", LIBINPUT_CONFIG_SCROLL_EDGE}},
        set_scroll_method},
    {"send-events",
        {{"enabled", LIBINPUT_CONFIG_SEND_EVENTS_ENABLED},
            {"disabled", LIBINPUT_CONFIG_SEND_EVENTS_DISABLED},
            {"disabled-on-external-mouse",
                LIBINPUT_CONFIG_SEND_EVENTS_DISABLED_ON_EXTERNAL_MOUSE}},
        set_send_events},
};
#define CHOICES (sizeof choices / sizeof choices[0])

/** What Settings has said, for each kind of device. */
static struct {
  bool has_speed;
  double speed;                       // -1 to 1
  const struct value *said[CHOICES];  // of each choice; NULL: nothing yet
} all[KINDS];

bool
zn_device_settings_set(const char *kind, const char *key, const char *value)
{
  int which = strcmp(kind, "mouse") == 0      ? MOUSE
              : strcmp(kind, "touchpad") == 0 ? TOUCHPAD
                                              : KINDS;
  if (which == KINDS) return false;
  if (strcmp(key, "speed") == 0) {
    all[which].has_speed = true;
    all[which].speed = strtod(value, NULL);
    return true;
  }
  for (size_t i = 0; i < CHOICES; i++) {
    if (strcmp(choices[i].key, key) != 0) continue;
    for (int j = 0; j < 4 && choices[i].values[j].name; j++) {
      if (strcmp(choices[i].values[j].name, value) != 0) continue;
      all[which].said[i] = &choices[i].values[j];
      return true;
    }
  }
  return false;
}

void
zn_device_settings_apply(struct wlr_input_device *wlr_device)
{
  if (wlr_device->type != WLR_INPUT_DEVICE_POINTER ||
      !wlr_input_device_is_libinput(wlr_device))
    return;
  struct libinput_device *device = wlr_libinput_get_device_handle(wlr_device);
  int kind = libinput_device_config_tap_get_finger_count(device) > 0 ? TOUCHPAD
                                                                     : MOUSE;
  // what a device doesn't have it refuses, and nothing happens
  if (all[kind].has_speed)
    libinput_device_config_accel_set_speed(device, all[kind].speed);
  for (size_t i = 0; i < CHOICES; i++) {
    if (all[kind].said[i]) choices[i].set(device, all[kind].said[i]->number);
  }
}

bool
zn_device_settings_is_natural_touchpad(void)
{
  const struct value *said = all[TOUCHPAD].said[0];  // natural-scroll
  return said == NULL || said->number;
}
