#pragma once

#include <stdbool.h>

struct wlr_input_device;

/**
 * Settings > Mouse & Touchpad, passed on to libinput: for all mice, or all
 * touchpads, also those plugged in later. Unset things stay as the device
 * comes. The desktop service sends them as in GNOME's settings, by the control
 * word "device mouse|touchpad KEY VALUE".
 *
 * @return false if there is no such kind, key or value
 */
bool zn_device_settings_set(
    const char *kind, const char *key, const char *value);

/** For a device that is new, and after every change. */
void zn_device_settings_apply(struct wlr_input_device *device);

/** Fingers on the touchpad pull the page along, not the view over it. */
bool zn_device_settings_is_natural_touchpad(void);
