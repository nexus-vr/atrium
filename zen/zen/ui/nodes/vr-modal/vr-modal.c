#include "zen/ui/nodes/vr-modal/vr-modal.h"

#include <cairo.h>
#include <math.h>
#include <string.h>
#include <zen-common.h>
#include <znr-remote.h>

#include "zen/screen/output.h"
#include "zen/server.h"
#include "zen/ui/nodes/vr-modal/headset-dialog.h"
#include "zen/ui/nodes/vr-modal/keybind-description.h"
#include "zigzag/cairo-util.h"
#include "zigzag/layout.h"
#include "zigzag/node.h"

#define BG_ALPHA 0.82

static void
zn_vr_modal_on_click(struct zigzag_node *node, double x, double y)
{
  UNUSED(node);
  UNUSED(x);
  UNUSED(y);
}

/** The Atrium logo (Open ring): a ring open at the top, the lit orb rising
 * through the gap. size: across, in px; (x, y) its centre. Same geometry as
 * fork/brand/make_open_ring.py (a 100 box). */
static void
zn_vr_modal_draw_logo(cairo_t *cr, double x, double y, double size)
{
  double k = size / 100.;
  double gap = 0.45;
  cairo_new_path(cr);
  cairo_arc(cr, x, y + 2 * k, 36 * k, -M_PI / 2 + gap, 3 * M_PI / 2 - gap);
  cairo_set_source_rgb(cr, 0.98, 0.98, 0.98);
  cairo_set_line_width(cr, 9 * k);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  cairo_stroke(cr);

  double r = 7 * k;
  y -= 34 * k;  // the orb, in the opening
  cairo_new_path(cr);
  cairo_pattern_t *light =
      cairo_pattern_create_radial(x - r * .35, y - r * .4, r * .05, x, y, r);
  cairo_pattern_add_color_stop_rgb(light, 0, 1, 1, 1);
  cairo_pattern_add_color_stop_rgb(light, .55, .86, .86, .86);
  cairo_pattern_add_color_stop_rgb(light, 1, .45, .45, .45);
  cairo_arc(cr, x, y, r, 0, 2 * M_PI);
  cairo_set_source(cr, light);
  cairo_fill(cr);
  cairo_pattern_destroy(light);
}

static bool
zn_vr_modal_render(struct zigzag_node *node, cairo_t *cr)
{
  double center_x = node->frame.width / 2;
  double center_y = node->frame.height / 2;

  // shadcn neutral-950, mostly covering the wallpaper
  cairo_set_source_rgba(cr, 0.039, 0.039, 0.039, BG_ALPHA);
  cairo_paint(cr);

  zn_vr_modal_draw_logo(cr, center_x, center_y - 130, 120);

  cairo_select_font_face(
      cr, "Geist", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
  cairo_set_source_rgb(cr, 0.98, 0.98, 0.98);
  cairo_set_font_size(cr, 30);
  zn_cairo_draw_text(cr, "Atrium is in your headset", center_x, center_y - 30,
      ZN_CAIRO_ANCHOR_CENTER, ZN_CAIRO_ANCHOR_CENTER);

  cairo_select_font_face(
      cr, "Geist", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
  cairo_set_source_rgb(cr, 0.64, 0.64, 0.64);
  cairo_set_font_size(cr, 15);
  zn_cairo_draw_text(cr, "Put it on to keep working in your space", center_x,
      center_y + 4, ZN_CAIRO_ANCHOR_CENTER, ZN_CAIRO_ANCHOR_CENTER);

  return true;
}

static const struct zigzag_node_impl implementation = {
    .on_click = zn_vr_modal_on_click,
    .render = zn_vr_modal_render,
};

static void
zn_vr_modal_init_frame(
    struct zigzag_node *node, double screen_width, double screen_height)
{
  node->pending.frame.x = 0.;
  node->pending.frame.y = 0.;
  node->pending.frame.width = screen_width;
  node->pending.frame.height = screen_height;
}

struct zn_vr_modal *
zn_vr_modal_create(
    struct zigzag_layout *zigzag_layout, struct wlr_renderer *renderer)
{
  struct zn_vr_modal *self;

  self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    goto err;
  }

  struct zigzag_node *zigzag_node =
      zigzag_node_create(&implementation, zigzag_layout, false, self);

  if (zigzag_node == NULL) {
    zn_error("Failed to create a zigzag_node");
    goto err_vr_modal;
  }
  self->zigzag_node = zigzag_node;

  self->headset_dialog =
      zn_vr_modal_item_headset_dialog_create(zigzag_layout, renderer);
  if (self->headset_dialog == NULL) {
    zn_error("Failed to create zn_vr_modal_item_headset_dialog");
    goto err_zigzag_node;
  }
  zigzag_node_add_child(
      self->zigzag_node, self->headset_dialog->zigzag_node, renderer);

  self->keybind_description =
      zn_vr_modal_item_keybind_description_create(zigzag_layout, renderer);
  if (!self->keybind_description) {
    zn_error("Failed to create zn_vr_modal_item_keybind_description");
    goto err_headset_dialog;
  }
  zigzag_node_add_child(
      self->zigzag_node, self->keybind_description->zigzag_node, renderer);

  zn_vr_modal_init_frame(self->zigzag_node,
      self->zigzag_node->layout->screen_width,
      self->zigzag_node->layout->screen_height);

  return self;

err_headset_dialog:
  zn_vr_modal_item_headset_dialog_destroy(self->headset_dialog);

err_zigzag_node:
  zigzag_node_destroy(self->zigzag_node);

err_vr_modal:
  free(self);

err:
  return NULL;
}

void
zn_vr_modal_destroy(struct zn_vr_modal *self)
{
  zn_vr_modal_item_headset_dialog_destroy(self->headset_dialog);
  zigzag_node_destroy(self->zigzag_node);
  free(self);
}
