#include "zen/view.h"

#include <math.h>
#include <string.h>
#include <wlr/util/edges.h>

// The frame around a window in VR: the outline, the bar that carries it and
// the buttons beside it. Drawn by zna/view-frame.c, hit-tested in zns/view.c.

// Window panel and bar sizes, in meters. The panel is the window itself (no
// glass border around it).
#define PANEL_MARGIN 0.002f  // room for the thin outline around the window
#define PANEL_RADIUS 0.020f  // the outline's; the window's is a margin less
#define BAR_GAP 0.014f
#define BAR_HEIGHT 0.011f
#define BAR_MAX_WIDTH 0.16f
#define BAR_WIDTH_RATIO 0.4f
#define BAR_HIGHLIGHT_GROWTH 0.016f
#define BAR_HIT_PADDING 0.012f
#define BUTTON_SIZE 0.026f   // diameter of close and the other round buttons
#define BAR_BUTTON_GAP 0.012f  // between the bar and the buttons beside it
#define BUTTON_GAP 0.0072f   // from button to button
#define RESIZE_GAP 0.010f    // between the window's corner and the arc
#define RESIZE_LENGTH 0.05f  // how far the arc reaches along each edge
#define CONTROL_HIT_PADDING 0.010f
#define EDGE_HIT 0.026f      // this far outside the window an edge can be dragged
#define CORNER_HIT 0.06f     // ... both edges this near a corner
#define HANDLE_LENGTH 0.06f  // of what lights up at an edge
#define TITLE_HEIGHT 0.026f
#define TITLE_MIN_WIDTH 0.2f  // the most it gets under a narrow picture...
#define TITLE_MAX_WIDTH 0.42f  // ... and anywhere
#define TITLE_LIFT 0.008f    // the title's lower edge, above the window's
#define TITLE_DROP 0.012f    // ... under a picture in the overview

static void
set_box(float box[4], float left, float top, float right, float bottom)
{
  box[0] = left;
  box[1] = top;
  box[2] = right;
  box[3] = bottom;
}

/** A control's box, and the area around it that counts as on it. */
static void
set_control(float box[4], float hit[4], float left, float top, float right,
    float bottom, float padding)
{
  set_box(box, left, top, right, bottom);
  set_box(hit, left - padding, top - padding, right + padding, bottom + padding);
}

static void
set_button(float box[4], float hit[4], float x, float y)
{
  float half = BUTTON_SIZE / 2.f;
  set_control(
      box, hit, x - half, y - half, x + half, y + half, CONTROL_HIT_PADDING);
}

static void
zn_view_layout_title(
    struct zn_view_floating_layout *layout, float top, float width)
{
  float center = (layout->panel[0] + layout->panel[2]) / 2.f;
  set_box(layout->title, center - width / 2.f, top, center + width / 2.f,
      top + TITLE_HEIGHT);
}

/** What lights up at the edges the ray is on: an arc, or a short bar there.
 * `controls`: where the bar's row begins and ends. */
static void
zn_view_layout_handle(struct zn_view *self,
    struct zn_view_floating_layout *layout, const float controls[2])
{
  const float *panel = layout->panel;
  uint32_t edges = self->floating.frame.edges;
  float at = self->floating.frame.edge_at;
  float reach = RESIZE_GAP + BAR_HEIGHT, half = HANDLE_LENGTH / 2.f;
  bool sideways = edges & (WLR_EDGE_LEFT | WLR_EDGE_RIGHT);
  bool upright = edges & (WLR_EDGE_TOP | WLR_EDGE_BOTTOM);

  if (sideways && upright) {
    float x = edges & WLR_EDGE_LEFT ? panel[0] : panel[2];
    float y = edges & WLR_EDGE_TOP ? panel[1] : panel[3];
    set_box(layout->handle,
        x - (edges & WLR_EDGE_LEFT ? reach : RESIZE_LENGTH),
        y - (edges & WLR_EDGE_TOP ? reach : RESIZE_LENGTH),
        x + (edges & WLR_EDGE_LEFT ? RESIZE_LENGTH : reach),
        y + (edges & WLR_EDGE_TOP ? RESIZE_LENGTH : reach));
  } else if (sideways) {
    float x = edges & WLR_EDGE_LEFT ? panel[0] - reach : panel[2] + RESIZE_GAP;
    set_box(layout->handle, x, at - half, x + BAR_HEIGHT, at + half);
  } else if (upright) {
    float y = edges & WLR_EDGE_TOP ? panel[1] - reach : panel[3] + RESIZE_GAP;
    if (edges & WLR_EDGE_BOTTOM) {  // beside the bar and its buttons
      float middle = (panel[0] + panel[2]) / 2.f;
      at = at < middle ? fminf(at, controls[0] - BAR_BUTTON_GAP - half)
                       : fmaxf(at, controls[1] + BAR_BUTTON_GAP + half);
    }
    set_box(layout->handle, at - half, y, at + half, y + BAR_HEIGHT);
  }
}

void
zn_view_get_floating_layout(
    struct zn_view *self, struct zn_view_floating_layout *layout)
{
  struct zn_view_frame *frame = &self->floating.frame;
  float ppm = self->floating.pixel_per_meter > 0
                  ? self->floating.pixel_per_meter
                  : 1000.f;

  // The window's own area, without its drop shadow.
  struct wlr_box geom;
  self->impl->get_window_geom(self, &geom);
  if (geom.width <= 0 || geom.height <= 0) {
    geom.x = 0;
    geom.y = 0;
    geom.width = self->surface->current.width;
    geom.height = self->surface->current.height;
  }

  float left = geom.x / ppm;
  float top = geom.y / ppm;
  float right = (geom.x + geom.width) / ppm;
  float bottom = (geom.y + geom.height) / ppm;

  // nothing there and never hit, unless it is set below
  memset(layout, 0, sizeof *layout);
  float *hits[] = {layout->bar_hit, layout->close_hit, layout->ask_hit,
      layout->lock_hit, layout->resize_hit, layout->minimize_hit,
      layout->maximize_hit, layout->above_hit};
  for (size_t i = 0; i < sizeof hits / sizeof hits[0]; i++)
    set_box(hits[i], 1, 1, 0, 0);

  if (self->floating.chromeless) {
    // The window is all there is: no glass around it, no bar to grab.
    set_box(layout->panel, left, top, right, bottom);
    return;
  }

  set_box(layout->panel, left - PANEL_MARGIN, top - PANEL_MARGIN,
      right + PANEL_MARGIN, bottom + PANEL_MARGIN);
  layout->panel_radius = PANEL_RADIUS;
  layout->panel_margin = PANEL_MARGIN;

  if (frame->picture) {
    if (frame->buttons[0] == ZN_VIEW_BUTTON_CLOSE)
      set_button(layout->close, layout->close_hit, right, top);
    zn_view_layout_title(layout, layout->panel[3] + TITLE_DROP,
        fmaxf(TITLE_MIN_WIDTH, fminf(right - left, TITLE_MAX_WIDTH)));
    return;
  }
  zn_view_layout_title(
      layout, bottom - TITLE_LIFT - TITLE_HEIGHT, TITLE_MAX_WIDTH);

  float bar_width = (right - left) * BAR_WIDTH_RATIO;
  if (bar_width > BAR_MAX_WIDTH) bar_width = BAR_MAX_WIDTH;
  if (self->floating.bar_highlighted) bar_width += BAR_HIGHLIGHT_GROWTH;
  float center = (left + right) / 2.f;
  float bar_top = layout->panel[3] + BAR_GAP;
  float middle = bar_top + BAR_HEIGHT / 2.f;
  set_control(layout->bar, layout->bar_hit, center - bar_width / 2.f, bar_top,
      center + bar_width / 2.f, bar_top + BAR_HEIGHT, BAR_HIT_PADDING);

  // left of the bar, the last of them next to it
  float controls[2] = {layout->bar[0], layout->bar[2]};
  float x = layout->bar[0] - BAR_BUTTON_GAP - BUTTON_SIZE / 2.f;
  for (int i = 2; i >= 0; i--) {
    switch (frame->buttons[i]) {
      case ZN_VIEW_BUTTON_NONE:
        continue;
      case ZN_VIEW_BUTTON_MINIMIZE:
        set_button(layout->minimize, layout->minimize_hit, x, middle);
        break;
      case ZN_VIEW_BUTTON_MAXIMIZE:
        set_button(layout->maximize, layout->maximize_hit, x, middle);
        break;
      case ZN_VIEW_BUTTON_CLOSE:
        set_button(layout->close, layout->close_hit, x, middle);
        break;
      case ZN_VIEW_BUTTON_ABOVE:
        break;
    }
    controls[0] = x - BUTTON_SIZE / 2.f;
    x -= BUTTON_SIZE + BUTTON_GAP;
  }

  if (!self->floating.no_ask) {  // Zen's own panels: neither
    x = layout->bar[2] + BAR_BUTTON_GAP + BUTTON_SIZE / 2.f;
    set_button(layout->ask, layout->ask_hit, x, middle);
    x += BUTTON_SIZE + BUTTON_GAP;
    set_button(layout->lock, layout->lock_hit, x, middle);
    if (frame->above) {
      x += BUTTON_SIZE + BUTTON_GAP;
      set_button(layout->above, layout->above_hit, x, middle);
    }
    controls[1] = x + BUTTON_SIZE / 2.f;
  }

  if (self->floating.docked) return;
  uint32_t corner = WLR_EDGE_BOTTOM | WLR_EDGE_RIGHT;
  if ((frame->movable & corner) == corner) {
    // resize handle: an arc hugging the bottom-right corner, just outside it
    float reach = RESIZE_GAP + BAR_HEIGHT;
    // a small window's buttons come close: stop short of them
    float start = fminf(layout->panel[2] - PANEL_RADIUS,
        fmaxf(layout->panel[2] - RESIZE_LENGTH, controls[1] + BUTTON_GAP));
    set_control(layout->resize, layout->resize_hit, start, layout->panel[3] - RESIZE_LENGTH,
        layout->panel[2] + reach, layout->panel[3] + reach,
        CONTROL_HIT_PADDING);
  }
  zn_view_layout_handle(self, layout, controls);
}

uint32_t
zn_view_get_edges_at(const struct zn_view *self,
    const struct zn_view_floating_layout *layout, float x, float y)
{
  const float *panel = layout->panel, *corner = layout->resize_hit;
  uint32_t movable = self->floating.docked ? 0 : self->floating.frame.movable;
  if (x > corner[0] && x < corner[2] && y > corner[1] && y < corner[3] &&
      (x > panel[2] || y > panel[3]))
    return WLR_EDGE_BOTTOM | WLR_EDGE_RIGHT;
  if (x < panel[0] - EDGE_HIT || x > panel[2] + EDGE_HIT ||
      y < panel[1] - EDGE_HIT || y > panel[3] + EDGE_HIT ||
      (x > panel[0] && x < panel[2] && y > panel[1] && y < panel[3]))
    return 0;

  // near a corner both, but never more than a third of an edge
  float near_x = fminf(CORNER_HIT, (panel[2] - panel[0]) / 3.f);
  float near_y = fminf(CORNER_HIT, (panel[3] - panel[1]) / 3.f);
  uint32_t edges = 0;
  bool beside = x < panel[0] || x > panel[2];
  bool above = y < panel[1] || y > panel[3];
  if (x < panel[0] + (above ? near_x : 0)) edges |= WLR_EDGE_LEFT;
  if (x > panel[2] - (above ? near_x : 0)) edges |= WLR_EDGE_RIGHT;
  if (y < panel[1] + (beside ? near_y : 0)) edges |= WLR_EDGE_TOP;
  if (y > panel[3] - (beside ? near_y : 0)) edges |= WLR_EDGE_BOTTOM;
  return edges & movable;
}

void
zn_view_set_locked(struct zn_view *self, bool locked)
{
  if (self->floating.locked == locked) return;
  self->floating.locked = locked;
  self->appearance_damage |= ZNA_VIEW_DAMAGE_GEOMETRY;
  zn_view_commit_appearance(self);
}

void
zn_view_set_controls_highlighted(
    struct zn_view *self, bool close, bool resize, bool ask, bool lock)
{
  if (self->floating.close_highlighted == close &&
      self->floating.resize_highlighted == resize &&
      self->floating.ask_highlighted == ask &&
      self->floating.lock_highlighted == lock) {
    return;
  }
  self->floating.lock_highlighted = lock;
  self->floating.close_highlighted = close;
  self->floating.resize_highlighted = resize;
  self->floating.ask_highlighted = ask;
  self->appearance_damage |= ZNA_VIEW_DAMAGE_GEOMETRY;
  zn_view_commit_appearance(self);
}

void
zn_view_set_hovered(struct zn_view *self, bool hovered)
{
  if (self->floating.hovered == hovered) return;
  self->floating.hovered = hovered;
  self->appearance_damage |= ZNA_VIEW_DAMAGE_GEOMETRY;
  zn_view_commit_appearance(self);
}

void
zn_view_set_bar_highlighted(struct zn_view *self, bool highlighted)
{
  if (self->floating.bar_highlighted == highlighted) return;
  self->floating.bar_highlighted = highlighted;
  self->appearance_damage |= ZNA_VIEW_DAMAGE_GEOMETRY;
  zn_view_commit_appearance(self);
}

void
zn_view_set_frame(struct zn_view *self, const struct zn_view_frame *frame)
{
  if (memcmp(&self->floating.frame, frame, sizeof *frame) == 0) return;
  self->floating.frame = *frame;
  self->appearance_damage |= ZNA_VIEW_DAMAGE_GEOMETRY;
  zn_view_commit_appearance(self);
}
