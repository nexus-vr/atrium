#include "zen/input/x11-drag.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_seat.h>
#include <xcb/xfixes.h>
#include <xwayland/xwm.h>

#include "zen-common.h"
#include "zen/input/input-manager.h"
#include "zen/input/seat.h"
#include "zen/server.h"

/**
 * An X11 app that drags something looks for the window under the X11 pointer
 * and talks to it (the XDND protocol). It takes its own window for that until
 * the ray is on another app's; then an invisible window of ours lies over
 * everything, says to X11 what the Wayland app answers, and hands on the data.
 *
 * The app hears of the pointer all the while: Xwayland would let go of the
 * button if the pointer left. So the pointer's focus stays where it is, and
 * the drag's grab passes on what the app must know.
 */

#define XDND_VERSION 5
#define TICK_MSEC 40        // the X11 app looks again where the pointer is
#define PATIENCE_MSEC 5000  // for data that doesn't come
#define ANSWER_MAX (1 << 20)  // of a property at once, in 4 bytes

struct x11_transfer {
  struct wl_list link;  // self.transfers
  xcb_window_t window;  // the data comes as a property of it
  int fd;
  bool in_parts, complete;
  struct wl_array data;
  size_t written;
  struct wl_event_source *writable;  // nullable
  struct wl_event_source *patience;
};

static struct {
  struct wlr_xwm *xwm;  // nullable: Xwayland never ran
  xcb_window_t window;  // the invisible one
  bool mapped;

  struct wlr_data_source *source;  // nullable: there is no drag
  struct wl_array atoms;           // xcb_atom_t: its types as X11 names them
  struct wlr_surface *origin;      // compared only; the app's window
  struct wlr_pointer_grab_interface grab;
  const struct wlr_pointer_grab_interface *wlr_grab;
  bool away, dragging;  // the ray is on another window; the button is down
  bool left_right;      // the last jiggle
  struct wl_event_source *tick;

  xcb_window_t peer;  // the X11 app's side of it
  bool must_finish;   // it has dropped and waits for us
  bool performed;
  struct wl_list transfers;
} self;

static struct wlr_seat *
get_seat(void)
{
  return zn_server_get_singleton()->input_manager->seat->wlr_seat;
}

static struct wl_event_loop *
get_loop(void)
{
  return wl_display_get_event_loop(zn_server_get_singleton()->display);
}

/* --- to the X11 app ---------------------------------------------------------- */

static void
send_to_peer(enum atom_name type, uint32_t flags, uint32_t action, int at)
{
  xcb_client_message_event_t event = {
      .response_type = XCB_CLIENT_MESSAGE,
      .format = 32,
      .window = self.peer,
      .type = self.xwm->atoms[type],
  };
  if (self.peer == XCB_WINDOW_NONE) return;
  event.data.data32[0] = self.window;
  event.data.data32[1] = flags;
  event.data.data32[at] = action;
  xcb_send_event(self.xwm->xcb_conn, 0, self.peer, XCB_EVENT_MASK_NO_EVENT,
      (const char *)&event);
  xcb_flush(self.xwm->xcb_conn);
}

/** Whether what the ray is on would take it. */
static void
send_status(void)
{
  bool taken = self.source && self.away && self.source->accepted &&
               self.source->current_dnd_action;
  // 2: it shall say each move, as the answer can change anywhere
  send_to_peer(DND_STATUS, taken ? 3 : 2,
      taken ? self.xwm->atoms[DND_ACTION_COPY] : XCB_ATOM_NONE, 4);
}

/** Once the other app is done and has all it asked for. */
static void
finish_if_done(void)
{
  if (!self.must_finish || self.source || !wl_list_empty(&self.transfers))
    return;
  self.must_finish = false;
  send_to_peer(DND_FINISHED, self.performed,
      self.performed ? self.xwm->atoms[DND_ACTION_COPY] : XCB_ATOM_NONE, 2);
  self.peer = XCB_WINDOW_NONE;
}

static void
set_mapped(bool mapped)
{
  if (self.mapped == mapped) return;
  self.mapped = mapped;
  xcb_connection_t *connection = self.xwm->xcb_conn;
  if (mapped) {
    uint32_t values[] = {0, 0, self.xwm->screen->width_in_pixels,
        self.xwm->screen->height_in_pixels, XCB_STACK_MODE_ABOVE};
    xcb_configure_window(connection, self.window,
        XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y | XCB_CONFIG_WINDOW_WIDTH |
            XCB_CONFIG_WINDOW_HEIGHT | XCB_CONFIG_WINDOW_STACK_MODE,
        values);
    xcb_map_window(connection, self.window);
  } else {
    xcb_unmap_window(connection, self.window);
  }
  xcb_flush(connection);
}

/* --- the data ---------------------------------------------------------------- */

static void
transfer_destroy(struct x11_transfer *transfer)
{
  wl_list_remove(&transfer->link);
  if (transfer->writable) wl_event_source_remove(transfer->writable);
  wl_event_source_remove(transfer->patience);
  xcb_destroy_window(self.xwm->xcb_conn, transfer->window);
  xcb_flush(self.xwm->xcb_conn);
  wl_array_release(&transfer->data);
  close(transfer->fd);
  free(transfer);
  finish_if_done();
}

static int
transfer_handle_impatience(void *data)
{
  zn_warn("An X11 app didn't hand over what was dragged");
  transfer_destroy(data);
  return 0;
}

static int
transfer_write(int fd, uint32_t mask, void *data)
{
  struct x11_transfer *transfer = data;
  UNUSED(mask);
  while (transfer->written < transfer->data.size) {
    ssize_t n = write(fd, (char *)transfer->data.data + transfer->written,
        transfer->data.size - transfer->written);
    if (n < 0 && errno == EINTR) continue;
    if (n < 0 && errno == EAGAIN) {
      if (transfer->writable == NULL)
        transfer->writable = wl_event_loop_add_fd(
            get_loop(), fd, WL_EVENT_WRITABLE, transfer_write, transfer);
      wl_event_source_timer_update(transfer->patience, PATIENCE_MSEC);
      return 0;
    }
    if (n < 0) break;  // the other end is closed
    transfer->written += n;
  }
  transfer_destroy(transfer);
  return 0;
}

/** A property of its window has (a part of) the data. */
static void
transfer_read(struct x11_transfer *transfer)
{
  struct wlr_xwm *xwm = self.xwm;
  xcb_get_property_reply_t *reply = xcb_get_property_reply(xwm->xcb_conn,
      xcb_get_property(xwm->xcb_conn, 1, transfer->window,
          xwm->atoms[DND_SELECTION], XCB_GET_PROPERTY_TYPE_ANY, 0, ANSWER_MAX),
      NULL);
  xcb_flush(xwm->xcb_conn);  // it is deleted: the app sends the next part
  if (reply == NULL) {
    transfer_destroy(transfer);
    return;
  }
  wl_event_source_timer_update(transfer->patience, PATIENCE_MSEC);
  size_t size = xcb_get_property_value_length(reply);
  if (reply->type == xwm->atoms[INCR]) {
    transfer->in_parts = true;
  } else {
    void *room = size > 0 ? wl_array_add(&transfer->data, size) : NULL;
    if (room) memcpy(room, xcb_get_property_value(reply), size);
    transfer->complete = !transfer->in_parts || size == 0;
  }
  free(reply);
  if (transfer->complete) transfer_write(transfer->fd, 0, transfer);
}

static struct x11_transfer *
find_transfer(xcb_window_t window)
{
  struct x11_transfer *transfer;
  wl_list_for_each (transfer, &self.transfers, link) {
    if (transfer->window == window) return transfer;
  }
  return NULL;
}

static xcb_window_t
create_window(uint32_t events)
{
  xcb_connection_t *connection = self.xwm->xcb_conn;
  xcb_window_t window = xcb_generate_id(connection);
  uint32_t values[] = {1, events};
  xcb_create_window(connection, XCB_COPY_FROM_PARENT, window,
      self.xwm->screen->root, 0, 0, 10, 10, 0, XCB_WINDOW_CLASS_INPUT_ONLY,
      XCB_COPY_FROM_PARENT, XCB_CW_OVERRIDE_REDIRECT | XCB_CW_EVENT_MASK,
      values);
  return window;
}

/* --- what the Wayland app sees ----------------------------------------------- */

static void
source_send(struct wlr_data_source *source, const char *mime_type, int fd)
{
  xcb_atom_t *atoms = self.atoms.data, target = XCB_ATOM_NONE;
  char **type;
  int i = 0;
  wl_array_for_each (type, &source->mime_types) {
    if (strcmp(*type, mime_type) == 0) target = atoms[i];
    i++;
  }
  struct x11_transfer *transfer =
      target == XCB_ATOM_NONE ? NULL : zalloc(sizeof *transfer);
  if (transfer == NULL) {
    close(fd);
    return;
  }
  fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
  transfer->fd = fd;
  wl_array_init(&transfer->data);
  transfer->window = create_window(XCB_EVENT_MASK_PROPERTY_CHANGE);
  transfer->patience = wl_event_loop_add_timer(
      get_loop(), transfer_handle_impatience, transfer);
  wl_event_source_timer_update(transfer->patience, PATIENCE_MSEC);
  wl_list_insert(&self.transfers, &transfer->link);
  xcb_convert_selection(self.xwm->xcb_conn, transfer->window,
      self.xwm->atoms[DND_SELECTION], target, self.xwm->atoms[DND_SELECTION],
      XCB_CURRENT_TIME);
  xcb_flush(self.xwm->xcb_conn);
}

static void
source_accept(struct wlr_data_source *source, uint32_t serial, const char *type)
{
  UNUSED(source);
  UNUSED(serial);
  UNUSED(type);
  if (self.dragging) send_status();
}

static void
source_dnd_action(struct wlr_data_source *source,
    enum wl_data_device_manager_dnd_action action)
{
  UNUSED(source);
  UNUSED(action);
  if (self.dragging) send_status();
}

static void
source_dnd_drop(struct wlr_data_source *source)
{
  UNUSED(source);
}

static void
source_dnd_finish(struct wlr_data_source *source)
{
  UNUSED(source);
  self.performed = true;
}

static void
source_destroy(struct wlr_data_source *source)
{
  self.source = NULL;
  self.dragging = false;
  self.atoms.size = 0;
  wl_event_source_timer_update(self.tick, 0);
  set_mapped(false);
  free(source);
  finish_if_done();
}

static const struct wlr_data_source_impl source_impl = {
    .send = source_send,
    .accept = source_accept,
    .destroy = source_destroy,
    .dnd_drop = source_dnd_drop,
    .dnd_finish = source_dnd_finish,
    .dnd_action = source_dnd_action,
};

/* --- the pointer ------------------------------------------------------------- */

/** The X11 app looks where the pointer is only when that moves. */
static void
jiggle(uint32_t time_msec)
{
  struct wlr_seat *seat = get_seat();
  if (seat->pointer_state.focused_surface != self.origin) return;
  self.left_right = !self.left_right;
  wlr_seat_pointer_send_motion(seat, time_msec,
      self.origin->current.width / 2.0 + self.left_right,
      self.origin->current.height / 2.0);
  wlr_seat_pointer_send_frame(seat);
}

static int
handle_tick(void *data)
{
  UNUSED(data);
  if (!self.dragging || !self.away) return 0;
  jiggle((uint32_t)zn_server_now_msec());
  wl_event_source_timer_update(self.tick, TICK_MSEC);
  return 0;
}

static void
grab_enter(struct wlr_seat_pointer_grab *grab, struct wlr_surface *surface,
    double sx, double sy)
{
  bool away = surface != self.origin;
  if (away) {
    self.wlr_grab->enter(grab, surface, sx, sy);
  } else {
    self.wlr_grab->clear_focus(grab);
  }
  if (away == self.away) return;
  self.away = away;
  set_mapped(away);
  wl_event_source_timer_update(self.tick, away ? 1 : 0);
}

static void
grab_motion(struct wlr_seat_pointer_grab *grab, uint32_t time_msec, double sx,
    double sy)
{
  if (self.away) {
    self.wlr_grab->motion(grab, time_msec, sx, sy);
  } else {
    wlr_seat_pointer_send_motion(grab->seat, time_msec, sx, sy);
  }
}

static uint32_t
grab_button(struct wlr_seat_pointer_grab *grab, uint32_t time_msec,
    uint32_t button, enum wlr_button_state state)
{
  struct wlr_seat *seat = grab->seat;
  uint32_t serial =
      wlr_seat_pointer_send_button(seat, time_msec, button, state);
  wlr_seat_pointer_send_frame(seat);
  // on the app's own window it has all been between the app and itself
  self.wlr_grab->button(grab, time_msec, button, state);  // may be its end
  if (seat->drag == NULL) self.dragging = false;
  return serial;
}

static void
grab_frame(struct wlr_seat_pointer_grab *grab)
{
  wlr_seat_pointer_send_frame(grab->seat);
}

/* --- from the X11 app -------------------------------------------------------- */

static bool
may_start(void)
{
  struct wlr_seat *seat = get_seat();
  struct wlr_surface *surface = seat->pointer_state.focused_surface;
  return self.source == NULL && !self.must_finish && seat->drag == NULL &&
         seat->pointer_state.button_count > 0 && surface &&
         seat->pointer_state.focused_client &&
         wlr_surface_is_xwayland_surface(surface);
}

static char *
name_type(xcb_atom_t atom)
{
  xcb_connection_t *connection = self.xwm->xcb_conn;
  if (atom == self.xwm->atoms[UTF8_STRING])
    return strdup("text/plain;charset=utf-8");
  if (atom == self.xwm->atoms[TEXT]) return strdup("text/plain");
  xcb_get_atom_name_reply_t *reply = xcb_get_atom_name_reply(
      connection, xcb_get_atom_name(connection, atom), NULL);
  if (reply == NULL) return NULL;
  char *name = strndup(
      xcb_get_atom_name_name(reply), xcb_get_atom_name_name_length(reply));
  free(reply);
  if (name && strchr(name, '/')) return name;
  free(name);  // TIMESTAMP and the like
  return NULL;
}

/** It has said what can be had: the drag begins for Wayland, too. */
static void
start(xcb_atom_t property)
{
  struct wlr_xwm *xwm = self.xwm;
  struct wlr_seat *seat = get_seat();
  xcb_get_property_reply_t *reply = xcb_get_property_reply(xwm->xcb_conn,
      xcb_get_property(
          xwm->xcb_conn, 1, self.window, property, XCB_ATOM_ATOM, 0, 256),
      NULL);
  if (reply == NULL || !may_start()) {
    free(reply);
    return;
  }

  struct wlr_data_source *source = zalloc(sizeof *source);
  if (source == NULL) {
    free(reply);
    return;
  }
  wlr_data_source_init(source, &source_impl);
  // whether it may be moved the app says later than Wayland wants to know
  source->actions = WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY;
  self.atoms.size = 0;
  xcb_atom_t *atoms = xcb_get_property_value(reply);
  int count = xcb_get_property_value_length(reply) / sizeof *atoms;
  for (int i = 0; i < count; i++) {
    char *name = name_type(atoms[i]), **each;
    if (name == NULL) continue;
    bool known = false;
    wl_array_for_each (each, &source->mime_types) {
      known = known || strcmp(*each, name) == 0;
    }
    char **type = known ? NULL : wl_array_add(&source->mime_types, sizeof name);
    if (type == NULL) {
      free(name);
      continue;
    }
    *type = name;
    xcb_atom_t *atom = wl_array_add(&self.atoms, sizeof *atom);
    if (atom) *atom = atoms[i];
  }
  free(reply);
  self.source = source;

  struct wlr_seat_pointer_state *pointer = &seat->pointer_state;
  struct wlr_seat_client *client = pointer->focused_client;
  struct wlr_drag *drag =
      self.atoms.size > 0 ? wlr_drag_create(client, source, NULL) : NULL;
  if (drag == NULL) {
    wlr_data_source_destroy(source);
    return;
  }
  self.origin = pointer->focused_surface;
  self.away = self.performed = false;
  self.dragging = true;
  self.wlr_grab = drag->pointer_grab.interface;
  self.grab = *self.wlr_grab;
  self.grab.enter = grab_enter;
  self.grab.motion = grab_motion;
  self.grab.button = grab_button;
  self.grab.frame = grab_frame;
  drag->pointer_grab.interface = &self.grab;

  // wlroots would now take the pointer from Xwayland, which would let go of
  // the button; and take what is dragged from the app, to offer it to X11
  pointer->focused_client = NULL;
  pointer->focused_surface = NULL;
  wl_list_remove(&xwm->seat_start_drag.link);
  wlr_seat_start_pointer_drag(seat, drag, pointer->grab_serial);
  wl_signal_add(&seat->events.start_drag, &xwm->seat_start_drag);
  pointer->focused_client = client;
  pointer->focused_surface = self.origin;
  zn_info("Drag started in an X11 window");
}

static bool
handle_message(xcb_client_message_event_t *event)
{
  xcb_atom_t *atoms = self.xwm->atoms;
  if (event->window != self.window) return false;
  if (event->type == atoms[DND_ENTER] || event->type == atoms[DND_POSITION]) {
    self.peer = event->data.data32[0];
    if (event->type == atoms[DND_POSITION]) send_status();
  } else if (event->type == atoms[DND_DROP]) {
    self.peer = event->data.data32[0];
    self.must_finish = true;
    finish_if_done();
  }
  return true;
}

bool
zn_x11_drag_handle_event(struct wlr_xwm *xwm, xcb_generic_event_t *event)
{
  if (self.xwm != xwm) return false;
  uint8_t type = event->response_type & 0x7f;

  if (type == xwm->xfixes->first_event + XCB_XFIXES_SELECTION_NOTIFY) {
    xcb_xfixes_selection_notify_event_t *notify = (void *)event;
    if (notify->selection != xwm->atoms[DND_SELECTION] ||
        notify->owner == xwm->dnd_selection.window)
      return false;
    if (notify->owner == XCB_WINDOW_NONE) {
      if (self.source && self.dragging) wlr_data_source_destroy(self.source);
    } else if (may_start()) {
      xcb_convert_selection(xwm->xcb_conn, self.window, notify->selection,
          xwm->atoms[TARGETS], xwm->atoms[DND_TYPE_LIST], XCB_CURRENT_TIME);
      xcb_flush(xwm->xcb_conn);
    }
    return false;  // wlroots notes the owner
  }
  if (type == XCB_SELECTION_NOTIFY) {
    xcb_selection_notify_event_t *notify = (void *)event;
    struct x11_transfer *transfer = find_transfer(notify->requestor);
    if (transfer && notify->property != XCB_ATOM_NONE) {
      transfer_read(transfer);
    } else if (transfer) {
      transfer_destroy(transfer);
    } else if (notify->requestor == self.window) {
      if (notify->property != XCB_ATOM_NONE) start(notify->property);
    } else {
      return false;
    }
    return true;
  }
  if (type == XCB_PROPERTY_NOTIFY) {
    xcb_property_notify_event_t *notify = (void *)event;
    struct x11_transfer *transfer = find_transfer(notify->window);
    if (transfer == NULL) return false;
    if (transfer->in_parts && !transfer->complete &&
        notify->state == XCB_PROPERTY_NEW_VALUE)
      transfer_read(transfer);
    return true;
  }
  if (type == XCB_CLIENT_MESSAGE) return handle_message((void *)event);
  return false;
}

void
zn_x11_drag_init(struct wlr_xwayland *xwayland)
{
  struct wlr_xwm *xwm = xwayland->xwm;
  if (self.tick == NULL) {
    wl_list_init(&self.transfers);
    wl_array_init(&self.atoms);
    self.tick = wl_event_loop_add_timer(get_loop(), handle_tick, NULL);
  }
  self.xwm = xwm;  // a new one if Xwayland had to start again
  self.mapped = self.must_finish = false;
  self.window = create_window(0);
  uint32_t version = XDND_VERSION;
  xcb_change_property(xwm->xcb_conn, XCB_PROP_MODE_REPLACE, self.window,
      xwm->atoms[DND_AWARE], XCB_ATOM_ATOM, 32, 1, &version);
  xcb_flush(xwm->xcb_conn);
}
