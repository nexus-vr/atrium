#pragma once

#include <cglm/types.h>
#include <stdbool.h>
#include <stdint.h>

struct zns_view;

/**
 * A window's edges are dragged (zns_view::resizing), by the ray or the arrow
 * keys: the opposite ones stay put. On the wall or in the tiling grid the
 * neighbours make room.
 */
struct zns_resize {
  struct zns_view *view;

  double start_width, start_height;  // its size when it began, pixels
  double last_width, last_height;    // last size asked of the app
  int64_t last_request_msec;

  bool tiled;    // in the grid (zns/tiling.h)
  bool snapped;  // on the wall (zns/desktop.h)
  vec2 start_split;
};

/** @param edges enum wlr_edges */
void zns_resize_begin(
    struct zns_resize *self, struct zns_view *view, uint32_t edges);

/** The edges went that far since it began: meters on the window, x right and
 * y down; no farther than the app and the wall allow, `moved` is that then.
 * `last`: exactly there, now. */
void zns_resize_to(struct zns_resize *self, vec2 moved, bool last);

void zns_resize_end(struct zns_resize *self);
