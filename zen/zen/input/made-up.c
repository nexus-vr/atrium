#include "zen/input/made-up.h"

#include <linux/input-event-codes.h>
#include <stdio.h>
#include <string.h>
#include <wlr/interfaces/wlr_input_device.h>
#include <wlr/interfaces/wlr_pointer.h>
#include <wlr/interfaces/wlr_tablet_tool.h>
#include <wlr/interfaces/wlr_touch.h>
#include <wlr/types/wlr_tablet_tool.h>

#include "zen-common.h"
#include "zen/input/input-manager.h"
#include "zen/server.h"

static struct wlr_input_device pad, screen, tablet;

/** Plugs it in before its first use; false if it was there. */
static bool
plug_in(struct wlr_input_device *device, enum wlr_input_device_type type)
{
  static const struct wlr_input_device_impl impl = {0};
  if (device->impl) return false;
  wlr_input_device_init(device, type, &impl, "Made up", 0, 0);
  return true;
}

static void
swipe(uint32_t now, unsigned int fingers, double x, double y)
{
  const int steps = 10;
  struct wlr_event_pointer_swipe_begin begin = {&pad, now, fingers};
  struct wlr_event_pointer_swipe_update update = {
      &pad, now, fingers, x / steps, y / steps};
  struct wlr_event_pointer_swipe_end end = {&pad, now, false};
  wl_signal_emit(&pad.pointer->events.swipe_begin, &begin);
  for (int i = 0; i < steps; i++)
    wl_signal_emit(&pad.pointer->events.swipe_update, &update);
  wl_signal_emit(&pad.pointer->events.swipe_end, &end);
}

static void
pinch(uint32_t now, unsigned int fingers, double scale)
{
  const int steps = 10;
  struct wlr_event_pointer_pinch_begin begin = {&pad, now, fingers};
  struct wlr_event_pointer_pinch_end end = {&pad, now, false};
  wl_signal_emit(&pad.pointer->events.pinch_begin, &begin);
  for (int i = 1; i <= steps; i++) {
    struct wlr_event_pointer_pinch_update update = {
        &pad, now, fingers, 0, 0, 1 + (scale - 1) * i / steps, 0};
    wl_signal_emit(&pad.pointer->events.pinch_update, &update);
  }
  wl_signal_emit(&pad.pointer->events.pinch_end, &end);
}

static void
mouse(uint32_t now, double x, double y, const char *button)
{
  struct wlr_event_pointer_motion motion = {&pad, now, x, y, x, y};
  struct wlr_event_pointer_button click = {&pad, now, BTN_LEFT,
      button[0] == 'p' ? WLR_BUTTON_PRESSED : WLR_BUTTON_RELEASED};
  wl_signal_emit(&pad.pointer->events.motion, &motion);
  if (button[0]) wl_signal_emit(&pad.pointer->events.button, &click);
  wl_signal_emit(&pad.pointer->events.frame, pad.pointer);
}

static void
finger(uint32_t now, int id, const char *how, double x, double y)
{
  struct wlr_touch *touch = screen.touch;
  if (strcmp(how, "down") == 0) {
    struct wlr_event_touch_down event = {&screen, now, id, x, y};
    wl_signal_emit(&touch->events.down, &event);
  } else if (strcmp(how, "move") == 0) {
    struct wlr_event_touch_motion event = {&screen, now, id, x, y};
    wl_signal_emit(&touch->events.motion, &event);
  } else {
    struct wlr_event_touch_up event = {&screen, now, id};
    wl_signal_emit(&touch->events.up, &event);
  }
  wl_signal_emit(&touch->events.frame, NULL);
}

static void
pen(uint32_t now, const char *how, double x, double y, double pressure)
{
  static struct wlr_tablet_tool tool;
  struct wlr_tablet *events = tablet.tablet;
  if (tool.type == 0) {
    tool.type = WLR_TABLET_TOOL_TYPE_PEN;
    tool.pressure = true;
    wl_signal_init(&tool.events.destroy);
  }
  if (strcmp(how, "button") == 0) {
    struct wlr_event_tablet_tool_button event = {&tablet, &tool, now,
        BTN_STYLUS2, x > 0 ? WLR_BUTTON_PRESSED : WLR_BUTTON_RELEASED};
    wl_signal_emit(&events->events.button, &event);
    return;
  }
  if (strcmp(how, "in") == 0 || strcmp(how, "out") == 0) {
    struct wlr_event_tablet_tool_proximity event = {&tablet, &tool, now, x, y,
        how[0] == 'i' ? WLR_TABLET_TOOL_PROXIMITY_IN
                      : WLR_TABLET_TOOL_PROXIMITY_OUT};
    wl_signal_emit(&events->events.proximity, &event);
    return;
  }
  if (strcmp(how, "move") != 0) {
    struct wlr_event_tablet_tool_tip event = {&tablet, &tool, now, x, y,
        how[0] == 'd' ? WLR_TABLET_TOOL_TIP_DOWN : WLR_TABLET_TOOL_TIP_UP};
    wl_signal_emit(&events->events.tip, &event);
  }
  struct wlr_event_tablet_tool_axis event = {&tablet, &tool, now,
      WLR_TABLET_TOOL_AXIS_X | WLR_TABLET_TOOL_AXIS_Y |
          WLR_TABLET_TOOL_AXIS_PRESSURE,
      .x = x, .y = y, .pressure = pressure};
  wl_signal_emit(&events->events.axis, &event);
}

void
zn_made_up_device_do(const char *what)
{
  static const struct wlr_pointer_impl pointer_impl = {0};
  static const struct wlr_touch_impl touch_impl = {0};
  static const struct wlr_tablet_impl tablet_impl = {0};
  static struct wlr_pointer pointer;
  static struct wlr_touch touch;
  static struct wlr_tablet drawing;
  struct zn_server *server = zn_server_get_singleton();
  uint32_t now = (uint32_t)zn_server_now_msec();
  unsigned int fingers;
  int id;
  char how[8] = "";
  double x = 0, y = 0, pressure = 0;
  if (getenv("ZEN_TEST_IMMERSIVE") == NULL) return;

  if (sscanf(what, "swipe %u %lf %lf", &fingers, &x, &y) == 3 ||
      sscanf(what, "pinch %u %lf", &fingers, &x) == 2 ||
      sscanf(what, "mouse %lf %lf %7s", &x, &y, how) >= 2) {
    if (plug_in(&pad, WLR_INPUT_DEVICE_POINTER)) {
      wlr_pointer_init(&pointer, &pointer_impl);
      pad.pointer = &pointer;
      zn_input_manager_handle_new_wlr_input(server->input_manager, &pad);
    }
    if (what[0] == 's')
      swipe(now, fingers, x, y);
    else if (what[0] == 'p')
      pinch(now, fingers, x);
    else
      mouse(now, x, y, how);
  } else if (sscanf(what, "finger %d %7s %lf %lf", &id, how, &x, &y) >= 2) {
    if (plug_in(&screen, WLR_INPUT_DEVICE_TOUCH)) {
      wlr_touch_init(&touch, &touch_impl);
      screen.touch = &touch;
      zn_input_manager_handle_new_wlr_input(server->input_manager, &screen);
    }
    finger(now, id, how, x, y);
  } else if (sscanf(what, "pen %7s %lf %lf %lf", how, &x, &y, &pressure) >= 2) {
    if (plug_in(&tablet, WLR_INPUT_DEVICE_TABLET_TOOL)) {
      wlr_tablet_init(&drawing, &tablet_impl);
      tablet.tablet = &drawing;
      zn_input_manager_handle_new_wlr_input(server->input_manager, &tablet);
    }
    pen(now, how, x, y, pressure);
  }
}
