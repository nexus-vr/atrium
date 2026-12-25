#include "zen/input/gestures.h"

#include <math.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_pointer_gestures_v1.h>

#include "zen-common.h"
#include "zen/input/device-settings.h"
#include "zen/input/input-manager.h"
#include "zen/input/seat.h"
#include "zen/server.h"
#include "zen/shell/shell.h"

#define DESKTOP_FINGERS 3
#define SWIPE_DISTANCE 100  // libinput's units, about a centimeter

static struct wlr_pointer_gestures_v1 *global = NULL;

static struct wlr_seat *
zn_gestures_get_seat(void)
{
  zn_server_note_activity();
  return zn_server_get_singleton()->input_manager->seat->wlr_seat;
}

static void
zn_gestures_handle_swipe_begin(struct wl_listener *listener, void *data)
{
  struct zn_gestures *self =
      zn_container_of(listener, self, swipe_begin_listener);
  struct wlr_event_pointer_swipe_begin *event = data;
  self->swipe_fingers = event->fingers;
  self->swipe_x = self->swipe_y = 0;
  self->swipe_done = false;
  if (self->swipe_fingers != DESKTOP_FINGERS)
    wlr_pointer_gestures_v1_send_swipe_begin(
        global, zn_gestures_get_seat(), event->time_msec, event->fingers);
}

static void
zn_gestures_handle_swipe_update(struct wl_listener *listener, void *data)
{
  struct zn_gestures *self =
      zn_container_of(listener, self, swipe_update_listener);
  struct wlr_event_pointer_swipe_update *event = data;
  struct wlr_seat *seat = zn_gestures_get_seat();
  if (self->swipe_fingers != DESKTOP_FINGERS) {
    wlr_pointer_gestures_v1_send_swipe_update(
        global, seat, event->time_msec, event->dx, event->dy);
    return;
  }

  struct zn_server *server = zn_server_get_singleton();
  int way = zn_device_settings_is_natural_touchpad() ? 1 : -1;
  self->swipe_x += event->dx * way;
  self->swipe_y += event->dy * way;
  bool sideways = fabs(self->swipe_x) > fabs(self->swipe_y);
  double distance = sideways ? self->swipe_x : self->swipe_y;
  if (self->swipe_done || fabs(distance) < SWIPE_DISTANCE ||
      server->screen_locked)
    return;
  self->swipe_done = true;  // one step for each swipe
  zn_shell_command(server->shell,
      sideways ? (distance < 0 ? "workspace next" : "workspace prev")
               : (distance < 0 ? "overview on" : "overview off"));
}

static void
zn_gestures_handle_swipe_end(struct wl_listener *listener, void *data)
{
  struct zn_gestures *self =
      zn_container_of(listener, self, swipe_end_listener);
  struct wlr_event_pointer_swipe_end *event = data;
  if (self->swipe_fingers != DESKTOP_FINGERS)
    wlr_pointer_gestures_v1_send_swipe_end(
        global, zn_gestures_get_seat(), event->time_msec, event->cancelled);
}

static void
zn_gestures_handle_pinch_begin(struct wl_listener *listener, void *data)
{
  UNUSED(listener);
  struct wlr_event_pointer_pinch_begin *event = data;
  wlr_pointer_gestures_v1_send_pinch_begin(
      global, zn_gestures_get_seat(), event->time_msec, event->fingers);
}

static void
zn_gestures_handle_pinch_update(struct wl_listener *listener, void *data)
{
  UNUSED(listener);
  struct wlr_event_pointer_pinch_update *event = data;
  wlr_pointer_gestures_v1_send_pinch_update(global, zn_gestures_get_seat(),
      event->time_msec, event->dx, event->dy, event->scale, event->rotation);
}

static void
zn_gestures_handle_pinch_end(struct wl_listener *listener, void *data)
{
  UNUSED(listener);
  struct wlr_event_pointer_pinch_end *event = data;
  wlr_pointer_gestures_v1_send_pinch_end(
      global, zn_gestures_get_seat(), event->time_msec, event->cancelled);
}

static void
zn_gestures_handle_hold_begin(struct wl_listener *listener, void *data)
{
  UNUSED(listener);
  struct wlr_event_pointer_hold_begin *event = data;
  wlr_pointer_gestures_v1_send_hold_begin(
      global, zn_gestures_get_seat(), event->time_msec, event->fingers);
}

static void
zn_gestures_handle_hold_end(struct wl_listener *listener, void *data)
{
  UNUSED(listener);
  struct wlr_event_pointer_hold_end *event = data;
  wlr_pointer_gestures_v1_send_hold_end(
      global, zn_gestures_get_seat(), event->time_msec, event->cancelled);
}

#define EACH_GESTURE(DO) \
  DO(swipe_begin)        \
  DO(swipe_update)       \
  DO(swipe_end)          \
  DO(pinch_begin)        \
  DO(pinch_update)       \
  DO(pinch_end)          \
  DO(hold_begin)         \
  DO(hold_end)

void
zn_gestures_init(struct zn_gestures *self, struct wlr_pointer *pointer)
{
#define LISTEN(name)                                                \
  self->name##_listener.notify = zn_gestures_handle_##name;         \
  wl_signal_add(&pointer->events.name, &self->name##_listener);
  EACH_GESTURE(LISTEN)
}

void
zn_gestures_fini(struct zn_gestures *self)
{
#define FORGET(name) wl_list_remove(&self->name##_listener.link);
  EACH_GESTURE(FORGET)
}

void
zn_gestures_create_global(struct wl_display *display)
{
  global = wlr_pointer_gestures_v1_create(display);
}
