#include "zen/input/tablet.h"

#include <linux/input-event-codes.h>
#include <wlr/types/wlr_tablet_tool.h>
#include <wlr/types/wlr_tablet_v2.h>

#include "zen-common.h"
#include "zen/board.h"
#include "zen/cursor.h"
#include "zen/input/pointer.h"
#include "zen/input/touch.h"
#include "zen/scene.h"
#include "zen/server.h"
#include "zen/view.h"

static struct wlr_tablet_manager_v2 *manager;

static struct wlr_tablet_v2_tablet_tool *
zn_tablet_get_tool(struct wlr_tablet_tool *tool)
{
  if (tool->data == NULL)  // wlroots frees it with the tool
    tool->data = wlr_tablet_tool_create(manager,
        zn_server_get_singleton()->input_manager->seat->wlr_seat, tool);
  return tool->data;
}

/** The surface under the pen; nullable. On the monitor `board` is where the
 * pointer goes. */
static struct wlr_surface *
zn_tablet_get_surface(struct zn_tablet *self, struct zn_board **board,
    double *board_x, double *board_y, double *surface_x, double *surface_y,
    struct zn_view **view)
{
  struct zn_server *server = zn_server_get_singleton();
  *board_x = self->x;
  *board_y = self->y;
  *board = zn_touch_get_board(board_x, board_y);
  if (*board)
    return zn_board_get_surface_at(
        *board, *board_x, *board_y, surface_x, surface_y, view);

  *view = server->scene->focused_view;
  if (*view == NULL) return NULL;
  struct wlr_fbox box;
  zn_view_get_surface_fbox(*view, &box);
  return (*view)->impl->get_wlr_surface_at(
      *view, self->x * box.width, self->y * box.height, surface_x, surface_y);
}

/** The pen is somewhere else, or somebody else is there now. */
static void
zn_tablet_move(struct zn_tablet *self, struct wlr_tablet_v2_tablet_tool *tool,
    uint32_t time_msec)
{
  struct zn_cursor *cursor = zn_server_get_singleton()->scene->cursor;
  struct zn_board *board;
  struct zn_view *view = NULL;
  double x, y, surface_x, surface_y;
  struct wlr_surface *surface = zn_tablet_get_surface(
      self, &board, &x, &y, &surface_x, &surface_y, &view);

  if (!self->pointing && surface &&
      wlr_surface_accepts_tablet_v2(self->wlr_tablet, surface)) {
    wlr_tablet_v2_tablet_tool_notify_proximity_in(
        tool, self->wlr_tablet, surface);
    if (tool->focused_surface == surface)  // not while it draws in another
      wlr_tablet_v2_tablet_tool_notify_motion(tool, surface_x, surface_y);
    if (board) {
      zn_cursor_move(cursor, board, x, y);
      zn_cursor_commit_appearance(cursor);
    }
    return;
  }
  wlr_tablet_v2_tablet_tool_notify_proximity_out(tool);
  if (board) {
    cursor->grab->impl->motion_absolute(cursor->grab, board, x, y, time_msec);
    zn_pointer_frame();
  }
}

static void
zn_tablet_handle_axis(struct wl_listener *listener, void *data)
{
  struct zn_tablet *self = zn_container_of(listener, self, axis_listener);
  struct wlr_event_tablet_tool_axis *event = data;
  struct wlr_tablet_v2_tablet_tool *tool = zn_tablet_get_tool(event->tool);
  uint32_t axes = event->updated_axes;
  if (axes & WLR_TABLET_TOOL_AXIS_X) self->x = event->x;
  if (axes & WLR_TABLET_TOOL_AXIS_Y) self->y = event->y;
  if (axes & (WLR_TABLET_TOOL_AXIS_X | WLR_TABLET_TOOL_AXIS_Y))
    zn_tablet_move(self, tool, event->time_msec);

  if (axes & WLR_TABLET_TOOL_AXIS_PRESSURE)
    wlr_tablet_v2_tablet_tool_notify_pressure(tool, event->pressure);
  if (axes & WLR_TABLET_TOOL_AXIS_DISTANCE)
    wlr_tablet_v2_tablet_tool_notify_distance(tool, event->distance);
  if (axes & (WLR_TABLET_TOOL_AXIS_TILT_X | WLR_TABLET_TOOL_AXIS_TILT_Y))
    wlr_tablet_v2_tablet_tool_notify_tilt(tool, event->tilt_x, event->tilt_y);
  if (axes & WLR_TABLET_TOOL_AXIS_ROTATION)
    wlr_tablet_v2_tablet_tool_notify_rotation(tool, event->rotation);
  if (axes & WLR_TABLET_TOOL_AXIS_SLIDER)
    wlr_tablet_v2_tablet_tool_notify_slider(tool, event->slider);
  if (axes & WLR_TABLET_TOOL_AXIS_WHEEL)
    wlr_tablet_v2_tablet_tool_notify_wheel(tool, event->wheel_delta, 0);
}

static void
zn_tablet_handle_proximity(struct wl_listener *listener, void *data)
{
  struct zn_tablet *self = zn_container_of(listener, self, proximity_listener);
  struct wlr_event_tablet_tool_proximity *event = data;
  struct wlr_tablet_v2_tablet_tool *tool = zn_tablet_get_tool(event->tool);
  self->x = event->x;
  self->y = event->y;
  if (event->state == WLR_TABLET_TOOL_PROXIMITY_IN) {
    zn_tablet_move(self, tool, event->time_msec);
  } else {
    wlr_tablet_v2_tablet_tool_notify_proximity_out(tool);
  }
}

static void
zn_tablet_handle_tip(struct wl_listener *listener, void *data)
{
  struct zn_tablet *self = zn_container_of(listener, self, tip_listener);
  struct wlr_event_tablet_tool_tip *event = data;
  struct wlr_tablet_v2_tablet_tool *tool = zn_tablet_get_tool(event->tool);
  self->x = event->x;
  self->y = event->y;
  zn_tablet_move(self, tool, event->time_msec);

  if (event->state == WLR_TABLET_TOOL_TIP_UP) {
    if (self->pointing) {
      self->pointing = false;
      zn_pointer_button(BTN_LEFT, WLR_BUTTON_RELEASED, event->time_msec);
      zn_pointer_frame();
    } else {
      wlr_tablet_v2_tablet_tool_notify_up(tool);
    }
  } else if (tool->focused_surface) {
    struct zn_board *board;
    struct zn_view *view = NULL;
    double unused[4];
    zn_tablet_get_surface(self, &board, &unused[0], &unused[1], &unused[2],
        &unused[3], &view);
    zn_scene_set_focused_view(zn_server_get_singleton()->scene, view);
    wlr_tablet_v2_tablet_tool_notify_down(tool);
    wlr_tablet_tool_v2_start_implicit_grab(tool);
  } else if (zn_server_get_singleton()->display_system ==
             ZN_DISPLAY_SYSTEM_SCREEN) {
    self->pointing = true;
    zn_pointer_button(BTN_LEFT, WLR_BUTTON_PRESSED, event->time_msec);
    zn_pointer_frame();
  }
}

static void
zn_tablet_handle_button(struct wl_listener *listener, void *data)
{
  UNUSED(listener);
  struct wlr_event_tablet_tool_button *event = data;
  struct wlr_tablet_v2_tablet_tool *tool = zn_tablet_get_tool(event->tool);
  if (tool->focused_surface) {
    wlr_tablet_v2_tablet_tool_notify_button(tool, event->button,
        (enum zwp_tablet_pad_v2_button_state)event->state);
  } else if (zn_server_get_singleton()->display_system ==
             ZN_DISPLAY_SYSTEM_SCREEN) {  // as in GNOME
    zn_pointer_button(event->button == BTN_STYLUS2 ? BTN_RIGHT : BTN_MIDDLE,
        event->state, event->time_msec);
    zn_pointer_frame();
  }
}

struct zn_tablet *
zn_tablet_create(struct wlr_input_device *device)
{
  struct zn_tablet *self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    return NULL;
  }
  self->wlr_tablet = wlr_tablet_create(manager,
      zn_server_get_singleton()->input_manager->seat->wlr_seat, device);
  if (self->wlr_tablet == NULL) {
    free(self);
    return NULL;
  }
  self->axis_listener.notify = zn_tablet_handle_axis;
  wl_signal_add(&device->tablet->events.axis, &self->axis_listener);
  self->proximity_listener.notify = zn_tablet_handle_proximity;
  wl_signal_add(&device->tablet->events.proximity, &self->proximity_listener);
  self->tip_listener.notify = zn_tablet_handle_tip;
  wl_signal_add(&device->tablet->events.tip, &self->tip_listener);
  self->button_listener.notify = zn_tablet_handle_button;
  wl_signal_add(&device->tablet->events.button, &self->button_listener);
  return self;
}

void
zn_tablet_destroy(struct zn_tablet *self)
{
  wl_list_remove(&self->axis_listener.link);
  wl_list_remove(&self->proximity_listener.link);
  wl_list_remove(&self->tip_listener.link);
  wl_list_remove(&self->button_listener.link);
  free(self);
}

void
zn_tablet_create_global(struct wl_display *display)
{
  manager = wlr_tablet_v2_create(display);
}
