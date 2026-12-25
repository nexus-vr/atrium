#include <stdint.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_surface.h>
#include <wlr/xwayland.h>
#include <xcb/xcbext.h>
#include <xdg-system-bell-v1-protocol.h>
#include <xwayland/xwm.h>
#include <zen-common.h>

#include "picture.h"
#include "zen/bell.h"
#include "zen/hook.h"
#include "zen/input/input-manager.h"
#include "zen/input/seat.h"
#include "zen/input/x11-drag.h"
#include "zen/server.h"
#include "zen/view.h"

/** The bell of a terminal, or of an app that can't do what you want: its window
 * flashes if the user wants that, and the hook "bell" plays the sound (it knows
 * if that is wanted). It comes by xdg_system_bell_v1, gtk_shell1, or from an
 * X11 app. */

// No faster than this: three flashes a second can harm some people
#define BELL_INTERVAL_MSEC 400

static bool visual = false;  // as GNOME's setting is

void
zn_bell_set_visual(bool on)
{
  visual = on;
}

void
zn_bell_ring(struct wlr_surface *surface)
{
  static int64_t rung_msec = 0;
  struct zn_server *server = zn_server_get_singleton();
  int64_t now = zn_server_now_msec();
  if (now - rung_msec < BELL_INTERVAL_MSEC || server->screen_locked) return;
  rung_msec = now;

  zn_hook_run("bell", NULL);
  if (!visual) return;
  if (surface == NULL)
    surface =
        server->input_manager->seat->wlr_seat->keyboard_state.focused_surface;
  if (surface) surface = wlr_surface_get_root_surface(surface);

  struct zn_view *view;
  wl_list_for_each (view, &server->scene->view_list, link) {
    if (view->surface == surface) zn_view_flash(view);
  }
}

/* --- xdg_system_bell_v1 ---------------------------------------------------- */

static void
handle_ring(struct wl_client *client, struct wl_resource *resource,
    struct wl_resource *surface)
{
  UNUSED(client);
  UNUSED(resource);
  zn_bell_ring(surface ? wlr_surface_from_resource(surface) : NULL);
}

static const struct xdg_system_bell_v1_interface interface = {
    .destroy = zn_protocol_handle_destroy,
    .ring = handle_ring,
};

/* --- X11 apps: the bell events of the XKB extension, by hand --------------- */

#define XKB_USE_EXTENSION 0
#define XKB_SELECT_EVENTS 1
#define XKB_CORE_KEYBOARD 0x100
#define XKB_BELL_NOTIFY 8

static xcb_extension_t xkb = {.name = "XKEYBOARD"};

struct xkb_use_extension {
  uint8_t major, minor;
  uint16_t length, wanted_major, wanted_minor;
};

struct xkb_select_events {
  uint8_t major, minor;
  uint16_t length, device, affect_which, clear, select_all, affect_map, map;
};

struct xkb_bell_notify {
  uint8_t response_type, xkb_type;
  uint16_t sequence;
  uint32_t time;
  uint8_t device, bell_class, bell_id, percent;
  uint16_t pitch, duration;
  uint32_t name, window;
  uint8_t event_only, pad[7];
};

static unsigned int
xkb_send(xcb_connection_t *connection, uint8_t opcode, void *request,
    size_t size, bool has_reply)
{
  xcb_protocol_request_t protocol = {
      .count = 1, .ext = &xkb, .opcode = opcode, .isvoid = !has_reply};
  struct iovec parts[3] = {{0}};  // the first two are for xcb
  parts[2].iov_base = request;
  parts[2].iov_len = size;
  return xcb_send_request(connection, 0, &parts[2], &protocol);
}

static int
handle_x11_event(struct wlr_xwm *xwm, xcb_generic_event_t *event)
{
  if (zn_x11_drag_handle_event(xwm, event)) {
    free(event);  // wlroots doesn't
    return 1;
  }
  const xcb_query_extension_reply_t *extension =
      xcb_get_extension_data(xwm->xcb_conn, &xkb);
  struct xkb_bell_notify *bell = (struct xkb_bell_notify *)event;
  if (extension == NULL || !extension->present ||
      (event->response_type & 0x7f) != extension->first_event ||
      bell->xkb_type != XKB_BELL_NOTIFY)
    return 0;

  // It names a window inside the app's, if any. All of an app's have the same
  // high bits.
  uint32_t mask = ~xcb_get_setup(xwm->xcb_conn)->resource_id_mask;
  struct wlr_surface *surface = NULL;
  struct wlr_xwayland_surface *window;
  wl_list_for_each (window, &xwm->surfaces, link) {
    if (window->surface == NULL || bell->window == 0) continue;
    if (window->window_id == bell->window) {
      surface = window->surface;
      break;
    }
    if ((window->window_id & mask) == (bell->window & mask))
      surface = window->surface;
  }
  zn_bell_ring(surface);
  return 1;
}

void
zn_bell_watch_x11(struct wlr_xwayland *xwayland)
{
  xcb_connection_t *connection = xwayland->xwm->xcb_conn;
  struct xkb_use_extension use = {.wanted_major = 1};
  struct xkb_select_events select = {
      .device = XKB_CORE_KEYBOARD,
      .affect_which = 1 << XKB_BELL_NOTIFY,
      .select_all = 1 << XKB_BELL_NOTIFY,
  };
  xcb_discard_reply(connection,
      xkb_send(connection, XKB_USE_EXTENSION, &use, sizeof use, true));
  xkb_send(connection, XKB_SELECT_EVENTS, &select, sizeof select, false);
  xcb_flush(connection);
  xwayland->user_event_handler = handle_x11_event;
}

void
zn_bell_init(struct wl_display *display)
{
  zn_protocol_add_global(
      display, &xdg_system_bell_v1_interface, 1, &interface);
}
