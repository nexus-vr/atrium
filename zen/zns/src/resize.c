#include "zns/resize.h"

#include <cglm/vec2.h>
#include <math.h>
#include <wlr/util/edges.h>
#include <zen-common.h>

#include "zen/server.h"
#include "zns/frame.h"
#include "zns/shell.h"
#include "zns/tiling.h"
#include "zns/view.h"

#define MIN_WIDTH 320.0   // pixels
#define MIN_HEIGHT 220.0
#define MAX_WIDTH 3200.0
#define MAX_HEIGHT 2200.0
#define STEP 4.0  // only ask the app for a new size every few pixels
// Each new size makes the app redraw and send its whole picture to the
// headset; asking more often than this only queued pictures up and lagged.
// The exact final size is sent when the drag ends.
#define REQUEST_INTERVAL_MSEC 50
// On the wall and in the grid the others get new sizes too, so less often.
#define SHARED_INTERVAL_MSEC 70
#define SETTLE_MSEC 1000  // the app draws the last size within this

/** A neighbour has to give or take room: on the wall or in the grid. */
static void
zns_resize_share(struct zns_resize *self, vec2 moved)
{
  struct zn_shell *shell = zn_server_get_singleton()->shell;
  uint32_t edges = self->view->resizing;
  if (self->tiled) {
    zns_tiling_resize_update(shell, edges, moved[0], moved[1]);
    return;
  }
  vec2 split, size;
  glm_vec2_copy(self->start_split, split);
  zns_desktop_get_wall_size(size);  // seen where the window is
  glm_vec2_scale(size, zns_desktop_get_share(self->view), size);
  if (edges & (WLR_EDGE_LEFT | WLR_EDGE_RIGHT)) split[0] += moved[0] / size[0];
  if (edges & (WLR_EDGE_TOP | WLR_EDGE_BOTTOM)) split[1] += moved[1] / size[1];
  zns_desktop_divide_wall(shell, split);
  glm_vec2_sub(shell->desktop.split, self->start_split, moved);
  glm_vec2_mul(moved, size, moved);
}

void
zns_resize_to(struct zns_resize *self, vec2 moved, bool last)
{
  struct zn_view *view = self->view->zn_view;
  uint32_t edges = self->view->resizing;
  int64_t since = zn_server_now_msec() - self->last_request_msec;
  if (self->tiled || self->snapped) {
    if (!last && since < SHARED_INTERVAL_MSEC) return;
    self->last_request_msec = zn_server_now_msec();
    zns_resize_share(self, moved);
    return;
  }

  // the app's own limits; it is asked for nothing beyond them
  uint32_t least_width = 0, least_height = 0;
  if (view->impl->get_min_size)
    view->impl->get_min_size(view, &least_width, &least_height);
  float ppm = view->floating.pixel_per_meter;
  float wider = edges & WLR_EDGE_RIGHT  ? moved[0]
                : edges & WLR_EDGE_LEFT ? -moved[0]
                                        : 0;
  float higher = edges & WLR_EDGE_BOTTOM ? moved[1]
                 : edges & WLR_EDGE_TOP  ? -moved[1]
                                         : 0;
  double width = self->start_width, height = self->start_height;
  if (wider != 0)
    width = round(fmin(
        fmax(width + wider * ppm, fmax(least_width, MIN_WIDTH)), MAX_WIDTH));
  if (higher != 0)
    height = round(fmin(fmax(height + higher * ppm,
        fmax(least_height, MIN_HEIGHT)), MAX_HEIGHT));
  moved[0] = copysignf(width - self->start_width, moved[0]) / ppm;
  moved[1] = copysignf(height - self->start_height, moved[1]) / ppm;

  bool other = width != self->last_width || height != self->last_height;
  bool far = fabs(width - self->last_width) >= STEP ||
             fabs(height - self->last_height) >= STEP;
  if (!other || !(last || (far && since >= REQUEST_INTERVAL_MSEC))) return;
  self->last_width = width;
  self->last_height = height;
  self->last_request_msec = zn_server_now_msec();
  view->impl->set_size(view, width, height);
}

void
zns_resize_begin(struct zns_resize *self, struct zns_view *view, uint32_t edges)
{
  struct zn_shell *shell = zn_server_get_singleton()->shell;
  self->view = view;
  self->start_width = self->last_width = view->area.width;
  self->start_height = self->last_height = view->area.height;
  self->last_request_msec = 0;
  self->tiled = zns_tiling_resize_begin(shell, view);
  self->snapped = view->snap.where != ZNS_SNAP_NONE;
  glm_vec2_copy(shell->desktop.split, self->start_split);

  view->held = true;
  view->resizing = edges;
  view->growing = self->tiled || self->snapped ? 0 : edges;
  view->growing_until = INT64_MAX;
  // (stretched where it is: in front of the others, its own place grows too)
  struct zns_view_lift lift = view->lift;
  zns_home_release_view(view);
  view->lift = lift;
  zns_frame_update(view);
}

void
zns_resize_end(struct zns_resize *self)
{
  if (self->tiled) zns_tiling_resize_end(zn_server_get_singleton()->shell);
  self->view->held = false;
  self->view->resizing = 0;
  self->view->growing_until = zn_server_now_msec() + SETTLE_MSEC;
  zns_dialogs_handle_moved(self->view);
  zns_frame_update(self->view);
}
