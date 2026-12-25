#include "zen/input/touch.h"

#include <linux/input-event-codes.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_touch.h>

#include "zen-common.h"
#include "zen/board.h"
#include "zen/cursor.h"
#include "zen/input/pointer.h"
#include "zen/scene.h"
#include "zen/screen-layout.h"
#include "zen/screen.h"
#include "zen/server.h"

#define NOBODY -1

/** Where each finger's window begins on the board. */
static struct {
  double x, y;
} origins[10];
static int32_t pointing = NOBODY;  // this finger is the pointer

static struct wlr_seat *
zn_touch_get_seat(void)
{
  return zn_server_get_singleton()->input_manager->seat->wlr_seat;
}

struct zn_board *
zn_touch_get_board(double *x, double *y)
{
  struct zn_server *server = zn_server_get_singleton();
  struct zn_screen *screen = NULL;
  zn_server_note_activity();
  if (server->display_system != ZN_DISPLAY_SYSTEM_SCREEN) return NULL;
  wl_list_for_each (
      screen, &server->scene->screen_layout->screen_list, link) {
    double width, height;
    zn_board_get_effective_size(screen->current_board, &width, &height);
    *x *= width;
    *y *= height;
    return screen->current_board;
  }
  return NULL;
}

static void
zn_touch_point_to(double x, double y, uint32_t time_msec)
{
  struct zn_cursor *cursor = zn_server_get_singleton()->scene->cursor;
  struct zn_board *board = zn_touch_get_board(&x, &y);
  if (board)
    cursor->grab->impl->motion_absolute(cursor->grab, board, x, y, time_msec);
}

static void
zn_touch_handle_down(struct wl_listener *listener, void *data)
{
  UNUSED(listener);
  struct wlr_event_touch_down *event = data;
  struct wlr_seat *seat = zn_touch_get_seat();
  double x = event->x, y = event->y, surface_x, surface_y;
  struct zn_view *view = NULL;
  struct zn_board *board = zn_touch_get_board(&x, &y);
  if (board == NULL || (uint32_t)event->touch_id >= ARRAY_LENGTH(origins))
    return;

  struct wlr_surface *surface =
      zn_board_get_surface_at(board, x, y, &surface_x, &surface_y, &view);
  struct wlr_seat_client *client =
      surface ? wlr_seat_client_for_wl_client(
                    seat, wl_resource_get_client(surface->resource))
              : NULL;
  if (client && !wl_list_empty(&client->touches)) {
    origins[event->touch_id].x = x - surface_x;
    origins[event->touch_id].y = y - surface_y;
    zn_scene_set_focused_view(zn_server_get_singleton()->scene, view);
    wlr_seat_touch_notify_down(seat, surface, event->time_msec, event->touch_id,
        surface_x, surface_y);
  } else if (pointing == NOBODY) {
    pointing = event->touch_id;
    zn_touch_point_to(event->x, event->y, event->time_msec);
    zn_pointer_button(BTN_LEFT, WLR_BUTTON_PRESSED, event->time_msec);
    zn_pointer_frame();
  }
}

static void
zn_touch_handle_motion(struct wl_listener *listener, void *data)
{
  UNUSED(listener);
  struct wlr_event_touch_motion *event = data;
  double x = event->x, y = event->y;
  if (event->touch_id == pointing) {
    zn_touch_point_to(x, y, event->time_msec);
    zn_pointer_frame();
  } else if (wlr_seat_touch_get_point(zn_touch_get_seat(), event->touch_id) &&
             zn_touch_get_board(&x, &y)) {
    wlr_seat_touch_notify_motion(zn_touch_get_seat(), event->time_msec,
        event->touch_id, x - origins[event->touch_id].x,
        y - origins[event->touch_id].y);
  }
}

static void
zn_touch_end(int32_t touch_id, uint32_t time_msec)
{
  if (touch_id == pointing) {
    pointing = NOBODY;
    zn_pointer_button(BTN_LEFT, WLR_BUTTON_RELEASED, time_msec);
    zn_pointer_frame();
  } else if (wlr_seat_touch_get_point(zn_touch_get_seat(), touch_id)) {
    wlr_seat_touch_notify_up(zn_touch_get_seat(), time_msec, touch_id);
  }
}

static void
zn_touch_handle_up(struct wl_listener *listener, void *data)
{
  UNUSED(listener);
  struct wlr_event_touch_up *event = data;
  zn_touch_end(event->touch_id, event->time_msec);
}

static void
zn_touch_handle_cancel(struct wl_listener *listener, void *data)
{
  UNUSED(listener);
  struct wlr_event_touch_cancel *event = data;
  zn_touch_end(event->touch_id, event->time_msec);
}

static void
zn_touch_handle_frame(struct wl_listener *listener, void *data)
{
  UNUSED(listener);
  UNUSED(data);
  wlr_seat_touch_notify_frame(zn_touch_get_seat());
}

struct zn_touch *
zn_touch_create(struct wlr_touch *touch)
{
  struct zn_touch *self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    return NULL;
  }
  self->down_listener.notify = zn_touch_handle_down;
  wl_signal_add(&touch->events.down, &self->down_listener);
  self->motion_listener.notify = zn_touch_handle_motion;
  wl_signal_add(&touch->events.motion, &self->motion_listener);
  self->up_listener.notify = zn_touch_handle_up;
  wl_signal_add(&touch->events.up, &self->up_listener);
  self->cancel_listener.notify = zn_touch_handle_cancel;
  wl_signal_add(&touch->events.cancel, &self->cancel_listener);
  self->frame_listener.notify = zn_touch_handle_frame;
  wl_signal_add(&touch->events.frame, &self->frame_listener);
  return self;
}

void
zn_touch_destroy(struct zn_touch *self)
{
  wl_list_remove(&self->down_listener.link);
  wl_list_remove(&self->motion_listener.link);
  wl_list_remove(&self->up_listener.link);
  wl_list_remove(&self->cancel_listener.link);
  wl_list_remove(&self->frame_listener.link);
  free(self);
}
