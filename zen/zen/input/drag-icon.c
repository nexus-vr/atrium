#include "zen/input/drag-icon.h"

#include <time.h>
#include <wlr/types/wlr_data_device.h>

#include "zen-common.h"
#include "zen/appearance/ray.h"
#include "zen/board.h"
#include "zen/cursor.h"
#include "zen/ray.h"
#include "zen/server.h"
#include "zen/view.h"

#define TICK_MSEC 33

/** What letting go would do, as the pointer themes call it. */
static const char *
zn_drag_icon_get_sign(struct wlr_drag *drag)
{
  if (drag->source == NULL) return "grabbing";  // known only to the app itself
  if (drag->focus == NULL || !drag->source->accepted) return "no-drop";
  switch (drag->source->current_dnd_action) {
    case WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY:
      return "copy";
    case WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE:
      return "move";
    case WL_DATA_DEVICE_MANAGER_DND_ACTION_ASK:
      return "dnd-ask";
    default:
      return "no-drop";
  }
}

static int
zn_drag_icon_handle_timer(void *data)
{
  struct zn_drag_icon *self = data;
  struct zn_cursor *cursor = zn_server_get_singleton()->scene->cursor;
  if (self->drag == NULL) return 0;

  zn_cursor_set_xcursor(cursor, zn_drag_icon_get_sign(self->drag));
  zn_cursor_commit_appearance(cursor);
  if (self->drag->icon) {  // the app may draw it anew
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    wlr_surface_send_frame_done(self->drag->icon->surface, &now);
  }
  wl_event_source_timer_update(self->timer, TICK_MSEC);
  return 0;
}

static void
zn_drag_icon_handle_icon_commit(struct wl_listener *listener, void *data)
{
  UNUSED(listener);
  struct wlr_surface *surface = data;
  struct zn_ray *ray = zn_server_get_singleton()->scene->ray;
  ray->drag.texture = wlr_surface_get_texture(surface);
  ray->drag.x = surface->sx;
  ray->drag.y = surface->sy;
  ray->drag.width = surface->current.width;
  ray->drag.height = surface->current.height;
  ray->drag.changed = true;
  zna_ray_commit(ray->appearance);
}

static void
zn_drag_icon_handle_icon_destroy(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_drag_icon *self =
      zn_container_of(listener, self, icon_destroy_listener);
  struct zn_ray *ray = zn_server_get_singleton()->scene->ray;
  wl_list_remove(&self->icon_destroy_listener.link);
  wl_list_remove(&self->icon_commit_listener.link);
  ray->drag.texture = NULL;
  zna_ray_commit(ray->appearance);
}

/** Let go over an X11 window: wlroots 0.15 would take that window for left by
 * the drag as this ends, and refuse it what was dropped. So it isn't told. */
static void
zn_drag_icon_handle_drag_drop(struct wl_listener *listener, void *data)
{
  UNUSED(listener);
  struct wlr_drag_drop_event *event = data;
  wl_list_init(&event->drag->events.focus.listener_list);
}

static void
zn_drag_icon_handle_drag_destroy(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_drag_icon *self =
      zn_container_of(listener, self, drag_destroy_listener);
  struct zn_cursor *cursor = zn_server_get_singleton()->scene->cursor;
  wl_list_remove(&self->drag_drop_listener.link);
  wl_list_remove(&self->drag_destroy_listener.link);
  self->drag = NULL;
  // until the app under the ray says what it wants
  zn_cursor_set_xcursor(cursor, "left_ptr");
  zn_cursor_commit_appearance(cursor);
}

static void
zn_drag_icon_handle_start_drag(struct wl_listener *listener, void *data)
{
  struct zn_drag_icon *self =
      zn_container_of(listener, self, start_drag_listener);
  struct zn_scene *scene = zn_server_get_singleton()->scene;
  struct wlr_drag *drag = data;

  self->drag = drag;
  wl_signal_add(&drag->events.drop, &self->drag_drop_listener);
  wl_signal_add(&drag->events.destroy, &self->drag_destroy_listener);
  wl_event_source_timer_update(self->timer, 1);

  if (drag->icon == NULL) return;
  wl_signal_add(&drag->icon->events.destroy, &self->icon_destroy_listener);
  wl_signal_add(
      &drag->icon->surface->events.commit, &self->icon_commit_listener);

  // as large as it was in its window
  struct zn_view *view = NULL;
  if (scene->cursor->board)
    zn_board_get_surface_at(scene->cursor->board, scene->cursor->x,
        scene->cursor->y, NULL, NULL, &view);
  scene->ray->drag.pixel_per_meter =
      view ? view->floating.pixel_per_meter : 1000;
  zn_drag_icon_handle_icon_commit(NULL, drag->icon->surface);
}

struct zn_drag_icon *
zn_drag_icon_create(struct wlr_seat *seat, struct wl_display *display)
{
  struct zn_drag_icon *self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    return NULL;
  }

  self->timer = wl_event_loop_add_timer(
      wl_display_get_event_loop(display), zn_drag_icon_handle_timer, self);
  self->start_drag_listener.notify = zn_drag_icon_handle_start_drag;
  wl_signal_add(&seat->events.start_drag, &self->start_drag_listener);
  self->drag_drop_listener.notify = zn_drag_icon_handle_drag_drop;
  self->drag_destroy_listener.notify = zn_drag_icon_handle_drag_destroy;
  self->icon_destroy_listener.notify = zn_drag_icon_handle_icon_destroy;
  self->icon_commit_listener.notify = zn_drag_icon_handle_icon_commit;
  return self;
}

void
zn_drag_icon_destroy(struct zn_drag_icon *self)
{
  wl_event_source_remove(self->timer);
  wl_list_remove(&self->start_drag_listener.link);
  free(self);
}
