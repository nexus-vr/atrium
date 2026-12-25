#pragma once

#include <wayland-server-core.h>

#include "zen/renderer/session.h"

/** Where the head or a hand is; it glides to where it is told to go. */
struct zn_test_pose {
  // x, y, z in meters; radians to the right of -z and up
  float now[5], from[5], to[5];
  int64_t start_msec;
  int msec;  // how long the glide takes
};

/**
 * Made-up head and controllers, only in tests (ZEN_TEST_IMMERSIVE): what a
 * headset would send goes to the same function, zen/xr-input.c. Tests steer
 * them with the control word "xr" through tests/vr.py:
 *
 *   xr head pose X Y Z RIGHT UP [MSEC]     meters, degrees
 *   xr left|right pose X Y Z RIGHT UP [MSEC]
 *   xr left|right turn RIGHT UP [MSEC]     that much further
 *   xr left|right at ID X Y [MSEC]         aims at that window's pixel, as in
 *                                          "click ID X Y"
 *   xr left|right on ID PART [MSEC]        ... at bar, close, ask, lock, resize
 *   xr left|right trigger|grip 0..1
 *   xr left|right stick X Y                -1..1, right and up
 *   xr left|right button a|b|x|y|menu|stick 0|1
 *   xr left|right controller|hand|off      what is seen there
 *
 * With MSEC the pose glides there, as an arm does. Nothing is sent before the
 * first word.
 */
struct zn_test_input {
  struct znr_xr_input_state state;
  struct zn_test_pose poses[3];  // left hand, right hand, head
  struct wl_event_source *timer;
};

/** Runs a line without its first word, "xr". */
void zn_test_input_run(struct zn_test_input *self, const char *line);

struct zn_test_input *zn_test_input_create(void);

void zn_test_input_destroy(struct zn_test_input *self);
