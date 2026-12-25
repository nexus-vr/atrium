#pragma once

#include <wayland-server-core.h>

struct wlr_input_device;
struct wlr_tablet_v2_tablet;

/**
 * A drawing tablet. Apps that know pens get all of it, also how hard the pen
 * presses and how it is held. In the headset the tablet is as large as the
 * window with the keyboard; on the monitor it is as large as that, and the pen
 * is also the pointer for everything else.
 */
struct zn_tablet {
  struct wlr_tablet_v2_tablet *wlr_tablet;
  double x, y;    // of the pen, 0 to 1
  bool pointing;  // its tip holds the pointer's button down

  struct wl_listener axis_listener;
  struct wl_listener proximity_listener;
  struct wl_listener tip_listener;
  struct wl_listener button_listener;
};

struct zn_tablet *zn_tablet_create(struct wlr_input_device *device);

void zn_tablet_destroy(struct zn_tablet *self);

/** What apps need to hear of them. */
void zn_tablet_create_global(struct wl_display *display);
