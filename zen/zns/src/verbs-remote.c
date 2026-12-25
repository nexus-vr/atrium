#include <stdio.h>
#include <time.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_seat.h>

#include "zen-common.h"
#include "zen/input/input-manager.h"
#include "zen/server.h"
#include "zen/view.h"
#include "zns/verbs.h"
#include "zns/view.h"
#include "zns/window-list.h"

/**
 * remote ID X Y [BUTTON 0|1]: the pointer of somebody at another computer (see
 * zen-home/portal/zen-remote), in the pixels of window ID; BUTTON, as in
 * linux/input-event-codes.h, goes down or up there
 */
static void
zns_verbs_remote_pointer(struct zn_shell *shell, const char *arguments)
{
  UNUSED(shell);
  static double left, top;  // of the surface that is pressed, in the window
  unsigned long id;
  float x, y;
  unsigned int button, down;
  int count =
      sscanf(arguments, "%lu %f %f %u %u", &id, &x, &y, &button, &down);
  if (count < 3) return;
  zn_server_note_activity();

  struct zns_view *window = zns_window_list_find(id);
  struct wlr_seat *seat =
      zn_server_get_singleton()->input_manager->seat->wlr_seat;
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  uint32_t time = now.tv_sec * 1000 + now.tv_nsec / 1000000;

  // while a button is held everything goes to what was pressed, also from
  // beside it; what is dragged goes to what is under it
  if (window && (seat->pointer_state.button_count == 0 || seat->drag)) {
    struct zn_view *view = window->zn_view;
    struct wlr_box geometry;
    double surface_x, surface_y;
    view->impl->get_window_geom(view, &geometry);
    struct wlr_surface *surface = view->impl->get_wlr_surface_at(
        view, geometry.x + x, geometry.y + y, &surface_x, &surface_y);
    if (surface) {
      left = x - surface_x;
      top = y - surface_y;
      wlr_seat_pointer_notify_enter(seat, surface, surface_x, surface_y);
    } else {
      wlr_seat_pointer_notify_clear_focus(seat);
    }
  }
  if (window) wlr_seat_pointer_notify_motion(seat, time, x - left, y - top);
  if (count == 5 && (window || !down))  // nothing stays pressed
    wlr_seat_pointer_notify_button(seat, time, button,
        down ? WLR_BUTTON_PRESSED : WLR_BUTTON_RELEASED);
  wlr_seat_pointer_notify_frame(seat);
}

/** Control words of a remote desktop. */
const struct zns_verb zns_verbs_remote[] = {
    {"remote", zns_verbs_remote_pointer, false},
    {0},
};
