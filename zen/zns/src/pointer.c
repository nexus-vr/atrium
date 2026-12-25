#include "zns/pointer.h"

#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/xwayland.h>
#include <zen-common.h>

#include "zen/input/input-manager.h"
#include "zen/input/seat.h"
#include "zen/server.h"
#include "zns/ray-grab/default.h"
#include "zns/shell.h"

static void
zns_pointer_watch(struct zns_pointer *self, struct wl_signal *unmap)
{
  wl_list_remove(&self->unmap_listener.link);
  wl_list_init(&self->unmap_listener.link);
  if (unmap) wl_signal_add(unmap, &self->unmap_listener);
}

static void
zns_pointer_handle_idle(void *data)
{
  struct zns_pointer *self = data;
  self->idle = NULL;
  zns_ray_grab_refresh();
}

static void
zns_pointer_handle_unmap(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zns_pointer *self = zn_container_of(listener, self, unmap_listener);
  struct zn_server *server = zn_server_get_singleton();
  zns_pointer_watch(self, NULL);
  wlr_seat_pointer_clear_focus(server->input_manager->seat->wlr_seat);
  if (self->idle == NULL)
    self->idle =
        wl_event_loop_add_idle(server->loop, zns_pointer_handle_idle, self);
}

static void
zns_pointer_handle_focus_change(struct wl_listener *listener, void *data)
{
  struct zns_pointer *self =
      zn_container_of(listener, self, focus_change_listener);
  struct wlr_seat_pointer_focus_change_event *event = data;
  struct wl_signal *unmap = NULL;
  if (event->new_surface) {
    struct wlr_surface *surface =
        wlr_surface_get_root_surface(event->new_surface);
    if (wlr_surface_is_xdg_surface(surface))
      unmap = &wlr_xdg_surface_from_wlr_surface(surface)->events.unmap;
    else if (wlr_surface_is_xwayland_surface(surface))
      unmap = &wlr_xwayland_surface_from_wlr_surface(surface)->events.unmap;
  }
  zns_pointer_watch(self, unmap);
}

void
zns_pointer_init(struct zn_shell *shell)
{
  struct zns_pointer *self = &shell->pointer;
  struct zn_server *server = zn_server_get_singleton();
  self->unmap_listener.notify = zns_pointer_handle_unmap;
  wl_list_init(&self->unmap_listener.link);
  self->focus_change_listener.notify = zns_pointer_handle_focus_change;
  wl_signal_add(&server->input_manager->seat->wlr_seat->pointer_state.events
                     .focus_change,
      &self->focus_change_listener);
}

void
zns_pointer_fini(struct zn_shell *shell)
{
  // (the seat is gone by now, and its signals with it)
  wl_list_remove(&shell->pointer.unmap_listener.link);
  if (shell->pointer.idle) wl_event_source_remove(shell->pointer.idle);
}
