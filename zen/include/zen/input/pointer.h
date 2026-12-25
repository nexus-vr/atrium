#pragma once

#include <wayland-server.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_pointer.h>

#include "zen/input/gestures.h"

struct zn_pointer {
  struct wl_listener button_listener;
  struct wl_listener motion_listener;
  struct wl_listener axis_listener;
  struct wl_listener frame_listener;
  struct zn_gestures gestures;
};

/** What a mouse does to the ray, or to the pointer on the monitor; a frame
 * ends what belongs together. */
void zn_pointer_move(double x, double y, uint32_t time_msec);

void zn_pointer_button(
    uint32_t button, enum wlr_button_state state, uint32_t time_msec);

void zn_pointer_frame(void);

/** The mouse has the pointer: no hand moved the ray after it did. */
bool zn_pointer_is_mouse(void);

/** What just turned the ray counts as the mouse. */
void zn_pointer_note_mouse(void);

struct zn_pointer *zn_pointer_create(struct wlr_input_device *input_device);

void zn_pointer_destroy(struct zn_pointer *self);
