#pragma once

#include <cairo.h>
#include <stdbool.h>
#include <stdint.h>

struct zn_view;
struct zn_view_floating_layout;

/** The round buttons left of the bar. */
enum zn_view_button {
  ZN_VIEW_BUTTON_NONE = 0,
  ZN_VIEW_BUTTON_MINIMIZE,
  ZN_VIEW_BUTTON_MAXIMIZE,
  ZN_VIEW_BUTTON_CLOSE,
  ZN_VIEW_BUTTON_ABOVE,  // right of the bar, by itself
};

/**
 * What the frame of a window in VR shows, besides the marks that are in
 * zn_view::floating. zns/src/frame.c decides, zna/view-frame.c draws.
 */
struct zn_view_frame {
  enum zn_view_button buttons[3];  // from left to right
  enum zn_view_button lit;  // the ray is on this one (close has its own mark)
  bool restores;   // the maximize button gives the old size back
  bool above;      // kept above the others: a button for that, to stop it
  uint32_t movable;  // edges that can be dragged (enum wlr_edges)
  uint32_t edges;  // the ray could resize these now
  float edge_at;   // ... and is there: from the left or the top, meters
  bool picture;    // in the overview: its title under it, and close at its
                   // corner if that is the first button
  bool chosen;     // ... the one that Enter picks stands out
  cairo_surface_t *icon;  // nullable: its app's, beside the title; not owned
  char title[128];  // empty: not shown now
};

/** Shows a window's frame like that from now on. */
void zn_view_set_frame(struct zn_view *self, const struct zn_view_frame *frame);

/** The edges (enum wlr_edges) that can be dragged from there: x, y as in the
 * layout, outside the window. 0: none. */
uint32_t zn_view_get_edges_at(const struct zn_view *self,
    const struct zn_view_floating_layout *layout, float x, float y);
