#include "view-frame.h"

#include <GLES3/gl32.h>
#include <cglm/affine.h>
#include <cglm/mat4.h>
#include <pango/pangocairo.h>
#include <string.h>
#include <wlr/util/edges.h>
#include <zen-common.h>

#include "zen/appearance/frame.h"
#include "zen/server.h"
#include "zen/view.h"

// The glass border reaches this far under the window, so it meets the window
// without a gap; the window hides the rest.
#define PANEL_UNDERLAP 0.006f

// columns each rectangle is cut into, so it can bend with the window
#define FRAME_CURVE_SEGMENTS 16

// the rectangles after the four sides of the outline, as in the shaders
enum zna_view_frame_part {
  PART_BAR = 0,
  PART_CLOSE,
  PART_HANDLE,
  PART_ASK,
  PART_LOCK,
  PART_MINIMIZE,
  PART_MAXIMIZE,
  PART_TITLE,
  PART_ABOVE,
  PART_GLASS,
  PART_COUNT,
};
#define FRAME_REGIONS (4 + PART_COUNT)

#define TITLE_SCALE 1900.f  // pixels in a meter: about as fine as the headset
#define TITLE_FONT "Geist, Noto Sans Medium"
#define TITLE_FONT_SIZE 0.0135f  // meters, as text in a window
#define TITLE_PADDING 0.013f     // on either side of the text
#define TITLE_ICON 0.02f         // its app's icon, left of the text
#define TITLE_ICON_PADDING 0.006f

static void
set_float(struct zna_base_unit *unit, const char *name, uint32_t size,
    uint32_t count, float *value)
{
  znr_gl_base_technique_gl_uniform_vector(unit->technique, 0, name,
      ZWN_GL_BASE_TECHNIQUE_UNIFORM_VARIABLE_TYPE_FLOAT, size, count, value);
}

/** Sends a picture to the headset, for a part of the frame. */
static void
zna_view_frame_read_picture(
    struct zna_base_unit *unit, cairo_surface_t *surface)
{
  if (!unit->has_renderer_objects) return;
  zna_base_unit_read_cairo_surface(unit, surface);
  znr_gl_sampler_parameter_i(unit->sampler0, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  znr_gl_sampler_parameter_i(unit->sampler0, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
}

/** The picture of the title, for the headset. Its width in meters. */
static float
zna_view_frame_draw_title(struct zna_base_unit *unit,
    const struct zn_view_frame *frame, float most, float height)
{
  static PangoContext *context = NULL;
  if (context == NULL) {
    context = pango_font_map_create_context(pango_cairo_font_map_get_default());
    // a window in the room isn't on the monitor's grid of coloured pixels
    cairo_font_options_t *smooth = cairo_font_options_create();
    cairo_font_options_set_antialias(smooth, CAIRO_ANTIALIAS_GRAY);
    cairo_font_options_set_hint_style(smooth, CAIRO_HINT_STYLE_NONE);
    pango_cairo_context_set_font_options(context, smooth);
    cairo_font_options_destroy(smooth);
  }

  PangoLayout *layout = pango_layout_new(context);
  PangoFontDescription *font = pango_font_description_from_string(TITLE_FONT);
  pango_font_description_set_absolute_size(
      font, TITLE_FONT_SIZE * TITLE_SCALE * PANGO_SCALE);
  pango_layout_set_font_description(layout, font);
  pango_font_description_free(font);
  pango_layout_set_single_paragraph_mode(layout, true);
  pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
  float left =
      frame->icon ? 2 * TITLE_ICON_PADDING + TITLE_ICON : TITLE_PADDING;
  pango_layout_set_width(
      layout, (most - left - TITLE_PADDING) * TITLE_SCALE * PANGO_SCALE);
  pango_layout_set_text(layout, frame->title, -1);

  PangoRectangle text;
  pango_layout_get_pixel_extents(layout, NULL, &text);
  int width = text.width + (left + TITLE_PADDING) * TITLE_SCALE;
  int lines = height * TITLE_SCALE;
  cairo_surface_t *surface =
      cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, lines);
  cairo_t *cr = cairo_create(surface);
  bool light = zn_server_get_singleton()->light_theme != frame->chosen;
  double tone = light ? 0.09 : 0.9;  // neutral-900 or -200
  cairo_set_source_rgb(cr, tone, tone, tone);
  cairo_move_to(cr, left * TITLE_SCALE - text.x,
      (lines - text.height) / 2.0 - text.y);
  pango_cairo_show_layout(cr, layout);
  if (frame->icon) {
    double scale = TITLE_ICON * TITLE_SCALE /
                   cairo_image_surface_get_width(frame->icon);
    cairo_translate(cr, TITLE_ICON_PADDING * TITLE_SCALE,
        (height - TITLE_ICON) / 2.0 * TITLE_SCALE);
    cairo_scale(cr, scale, scale);
    cairo_set_source_surface(cr, frame->icon, 0, 0);
    cairo_paint(cr);
  }
  cairo_destroy(cr);
  g_object_unref(layout);

  cairo_surface_flush(surface);
  zna_view_frame_read_picture(unit, surface);
  cairo_surface_destroy(surface);
  return width / TITLE_SCALE;
}

/** The title's box, as wide as its text (drawn again if that has changed). */
static void
zna_view_frame_update_title(
    struct zna_view *self, const float room[4], float box[4])
{
  struct zn_view *view = self->zn_view;
  const struct zn_view_frame *frame = &view->floating.frame;
  if (frame->title[0] == '\0' || room[2] <= room[0]) return;

  uint32_t drawn = zn_server_get_singleton()->light_theme ? 5381 : 5382;
  drawn = drawn * 33 + frame->chosen;
  drawn = drawn * 33 + (uintptr_t)frame->icon;
  drawn = drawn * 33 + (uint32_t)((room[2] - room[0]) * 1000);
  for (const char *c = frame->title; *c; c++)
    drawn = drawn * 33 + (unsigned char)*c;
  if (!self->frame_unit->has_texture_data ||
      drawn != view->floating.title_drawn) {
    view->floating.title_width = zna_view_frame_draw_title(
        self->frame_unit, frame, room[2] - room[0], room[3] - room[1]);
    view->floating.title_drawn = drawn;
  }
  float middle = (room[0] + room[2]) / 2.f;
  box[0] = middle - view->floating.title_width / 2.f;
  box[1] = room[1];
  box[2] = middle + view->floating.title_width / 2.f;
  box[3] = room[3];
}

/** All that the shaders take (view-frame.vert, .frag). */
struct zna_view_frame_look {
  mat4 local_model;
  float panel[4], radius, inset;
  float parts[PART_COUNT][4];  // empty: not drawn
  float lit[PART_COUNT];
  float handle[2];
  float curve_center, curve_radius;
  float locked, restores, hovered, bright, appear;
};

static void
zna_view_frame_send(
    struct zna_base_unit *unit, struct zna_view_frame_look *look)
{
  float light = zn_server_get_singleton()->light_theme;
  znr_gl_base_technique_gl_uniform_matrix(unit->technique, 0, "local_model", 4,
      4, 1, false, look->local_model[0]);
  set_float(unit, "panel_rect", 4, 1, look->panel);
  set_float(unit, "panel_radius", 1, 1, &look->radius);
  set_float(unit, "panel_inset", 1, 1, &look->inset);
  set_float(unit, "parts", 4, PART_COUNT, look->parts[0]);
  set_float(unit, "lit", 1, PART_COUNT, look->lit);
  set_float(unit, "handle", 2, 1, look->handle);
  set_float(unit, "curve_center", 1, 1, &look->curve_center);
  set_float(unit, "curve_radius", 1, 1, &look->curve_radius);
  set_float(unit, "locked", 1, 1, &look->locked);
  set_float(unit, "restores", 1, 1, &look->restores);
  set_float(unit, "hovered", 1, 1, &look->hovered);
  set_float(unit, "agent_highlight", 1, 1, &look->bright);
  set_float(unit, "appear", 1, 1, &look->appear);
  set_float(unit, "light", 1, 1, &light);
}

void
zna_view_frame_commit(struct zna_view *self)
{
  struct zn_view *view = self->zn_view;
  const struct zn_view_frame *frame = &view->floating.frame;
  struct zna_view_frame_look look = {
      .local_model = GLM_MAT4_IDENTITY_INIT,
      .lit =
          {
              [PART_BAR] = view->floating.bar_highlighted,
              [PART_CLOSE] = view->floating.close_highlighted,
              [PART_HANDLE] = view->floating.resize_highlighted,
              [PART_ASK] = view->floating.ask_highlighted,
              [PART_LOCK] = view->floating.lock_highlighted,
              [PART_MINIMIZE] = frame->lit == ZN_VIEW_BUTTON_MINIMIZE,
              [PART_MAXIMIZE] = frame->lit == ZN_VIEW_BUTTON_MAXIMIZE,
              [PART_ABOVE] = frame->lit == ZN_VIEW_BUTTON_ABOVE,
              [PART_TITLE] = frame->chosen,
          },
      .handle = {1, 1},  // the bottom right corner, unless the ray is...
      .locked = view->floating.locked,
      .restores = frame->restores,
      .hovered = view->floating.hovered,
      .bright = view->floating.agent_highlighted || frame->chosen,
      .appear = view->floating.appear,
  };
  if (frame->edges) {  // ... at others, or at just one edge
    look.handle[0] = !!(frame->edges & WLR_EDGE_RIGHT) -
                     !!(frame->edges & WLR_EDGE_LEFT);
    look.handle[1] = !!(frame->edges & WLR_EDGE_BOTTOM) -
                     !!(frame->edges & WLR_EDGE_TOP);
    if (look.handle[1] == 0) look.handle[0] = 0;
  }

  if (view->floating.placed && !view->floating.chromeless) {
    struct zn_view_floating_layout layout;
    zn_view_get_floating_layout(view, &layout);
    const float *boxes[PART_COUNT] = {
        [PART_BAR] = layout.bar,
        [PART_CLOSE] = layout.close,
        [PART_HANDLE] = frame->edges ? layout.handle : layout.resize,
        [PART_ASK] = layout.ask,
        [PART_LOCK] = layout.lock,
        [PART_MINIMIZE] = layout.minimize,
        [PART_MAXIMIZE] = layout.maximize,
        [PART_ABOVE] = layout.above,
    };
    for (int part = 0; part < PART_COUNT; part++) {
      if (boxes[part]) memcpy(look.parts[part], boxes[part], sizeof(float[4]));
    }
    zna_view_frame_update_title(self, layout.title, look.parts[PART_TITLE]);

    // measured from the panel's top-left corner
    float left = layout.panel[0];
    float top = layout.panel[1];
    for (int i = 0; i < 4; i++) {
      float origin = (i % 2 == 0) ? left : top;
      look.panel[i] = layout.panel[i] - origin;
      for (int part = 0; part < PART_COUNT; part++)
        look.parts[part][i] -= origin;
    }
    look.radius = layout.panel_radius;
    look.inset = layout.panel_margin + PANEL_UNDERLAP;
    look.curve_center = view->geometry.size[0] / 2.f - left;
    look.curve_radius = ZN_VIEW_CURVE_RADIUS;

    // geometry.transform's origin is the surface's top-left, y up; sit 2 mm
    // behind the window
    zna_view_appear_transform(view, look.local_model);
    glm_translate(look.local_model, (vec3){left, -top, -0.002f});
  } else {
    glm_scale(look.local_model, (vec3){0, 0, 0});  // not in VR: draw nothing
  }
  zna_view_frame_send(self->frame_unit, &look);
}

/* --- a frame without a window --------------------------------------------- */

struct zna_frame {
  struct zna_system *system;
  struct zna_base_unit *unit;
  // null when the current session does not exist, not null otherwise
  struct znr_virtual_object *virtual_object;
  struct zna_view_frame_look look;
  cairo_surface_t *picture;  // nullable

  struct wl_listener session_created_listener;
  struct wl_listener session_destroyed_listener;
};

static void
zna_frame_commit(struct zna_frame *self)
{
  if (self->virtual_object == NULL) return;
  zna_view_frame_send(self->unit, &self->look);
  znr_virtual_object_commit(self->virtual_object);
}

static void
zna_frame_handle_session_created(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zna_frame *self =
      zn_container_of(listener, self, session_created_listener);
  self->virtual_object = znr_virtual_object_create(self->system->dispatcher);
  zna_base_unit_setup_renderer_objects(
      self->unit, self->system->dispatcher, self->virtual_object);
  if (self->picture) zna_view_frame_read_picture(self->unit, self->picture);
  zna_frame_commit(self);
}

static void
zna_frame_handle_session_destroyed(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zna_frame *self =
      zn_container_of(listener, self, session_destroyed_listener);
  zna_base_unit_teardown_renderer_objects(self->unit);
  if (self->virtual_object) znr_virtual_object_destroy(self->virtual_object);
  self->virtual_object = NULL;
}

void
zna_frame_show(struct zna_frame *self, mat4 transform, vec2 size,
    float density, bool bright)
{
  struct zna_view_frame_look *look = &self->look;
  glm_mat4_copy(transform, look->local_model);
  look->panel[2] = size[0];
  look->panel[3] = size[1];
  look->radius = 0.020f;  // as a window's
  look->inset = 0.008f;
  memcpy(look->parts[PART_GLASS], look->panel, sizeof look->panel);
  look->lit[PART_GLASS] = density;
  look->curve_center = size[0] / 2.f;
  look->curve_radius = ZN_VIEW_CURVE_RADIUS;
  look->bright = bright;
  look->appear = 1.f;
  zna_frame_commit(self);
}

void
zna_frame_set_picture(struct zna_frame *self, cairo_surface_t *picture)
{
  if (self->picture) cairo_surface_destroy(self->picture);
  self->picture = cairo_surface_reference(picture);
  self->look.lit[PART_TITLE] = 1.f;
  zna_view_frame_read_picture(self->unit, picture);
  zna_frame_commit(self);
}

void
zna_frame_set_hovered(struct zna_frame *self, bool hovered)
{
  self->look.hovered = hovered;
  zna_frame_commit(self);
}

struct zna_frame *
zna_frame_create(struct zna_system *system)
{
  struct zna_frame *self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    return NULL;
  }
  self->system = system;
  self->unit = zna_view_frame_create_unit(system);
  self->session_created_listener.notify = zna_frame_handle_session_created;
  self->session_destroyed_listener.notify = zna_frame_handle_session_destroyed;
  zna_system_add_session_listeners(system, &self->session_created_listener,
      &self->session_destroyed_listener);
  if (system->current_session)
    zna_frame_handle_session_created(&self->session_created_listener, NULL);
  return self;
}

void
zna_frame_destroy(struct zna_frame *self)
{
  wl_list_remove(&self->session_created_listener.link);
  wl_list_remove(&self->session_destroyed_listener.link);
  zna_frame_handle_session_destroyed(&self->session_destroyed_listener, NULL);
  zna_base_unit_destroy(self->unit);
  if (self->picture) cairo_surface_destroy(self->picture);
  free(self);
}

/**
 * The outline around the window (four rectangles) and the parts above, of 2
 * triangles for each column; the vertex shader sizes them (view-frame.vert).
 */
struct zna_base_unit *
zna_view_frame_create_unit(struct zna_system *system)
{
  static float vertices[FRAME_REGIONS * FRAME_CURVE_SEGMENTS * 6][3];
  const float corners[6][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 0}, {1, 1}, {0, 1}};
  int n = 0;
  for (int region = 0; region < FRAME_REGIONS; region++) {
    for (int column = 0; column < FRAME_CURVE_SEGMENTS; column++) {
      for (int i = 0; i < 6; i++, n++) {
        vertices[n][0] =
            (column + corners[i][0]) / (float)FRAME_CURVE_SEGMENTS;
        vertices[n][1] = corners[i][1];
        vertices[n][2] = (float)region;
      }
    }
  }

  struct zwnr_mem_storage *vertex_buffer =
      zwnr_mem_storage_create(vertices, sizeof(vertices));

  struct wl_array vertex_attributes;
  wl_array_init(&vertex_attributes);

  struct zna_base_unit_vertex_attribute *attribute =
      wl_array_add(&vertex_attributes, sizeof *attribute);
  attribute->index = 0;
  attribute->size = 2;
  attribute->type = GL_FLOAT;
  attribute->normalized = GL_FALSE;
  attribute->stride = sizeof(vertices[0]);
  attribute->offset = 0;

  attribute = wl_array_add(&vertex_attributes, sizeof *attribute);
  attribute->index = 1;
  attribute->size = 1;
  attribute->type = GL_FLOAT;
  attribute->normalized = GL_FALSE;
  attribute->stride = sizeof(vertices[0]);
  attribute->offset = sizeof(float) * 2;

  union zwnr_gl_base_technique_draw_args draw_args;
  draw_args.arrays.mode = GL_TRIANGLES;
  draw_args.arrays.first = 0;
  draw_args.arrays.count = FRAME_REGIONS * FRAME_CURVE_SEGMENTS * 6;

  struct zna_base_unit *unit = zna_base_unit_create(system,
      ZNA_SHADER_VIEW_FRAME_VERTEX, ZNA_SHADER_VIEW_FRAME_FRAGMENT,
      vertex_buffer, &vertex_attributes, NULL,
      ZWNR_GL_BASE_TECHNIQUE_DRAW_METHOD_ARRAYS, draw_args);

  wl_array_release(&vertex_attributes);
  zwnr_mem_storage_unref(vertex_buffer);

  return unit;
}
