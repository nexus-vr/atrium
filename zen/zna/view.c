#include "view.h"

#include <GLES3/gl32.h>
#include <cglm/affine.h>
#include <cglm/mat4.h>
#include <math.h>
#include <string.h>
#include <zen-common.h>

#include "view-frame.h"
#include "zen/compose.h"
#include "zen/server.h"
#include "zen/view.h"

// columns the window is cut into, so it can bend
#define CURVE_SEGMENTS 32

void
zna_view_appear_transform(struct zn_view *view, mat4 out)
{
  glm_mat4_copy(view->geometry.transform, out);
  if (zn_view_is_absent(view) || view->floating.hidden) {  // draw nothing
    glm_scale(out, (vec3){0, 0, 0});
    return;
  }
  float appear = view->floating.appear;
  if (appear >= 1.f) return;
  float scale = 0.94f + 0.06f * appear;
  vec3 center = {view->geometry.size[0] / 2.f, -view->geometry.size[1] / 2.f, 0};
  glm_translate(out, center);
  glm_scale(out, (vec3){scale, scale, scale});
  glm_vec3_negate(center);
  glm_translate(out, center);
}

uint32_t
zna_view_commit(struct zna_view *self, uint32_t damage)
{
  struct zna_base_unit *unit = self->base_unit;
  if (!unit->has_renderer_objects) return 0;

  struct zn_view *view = self->zn_view;
  bool absent = zn_view_is_absent(view);
  uint32_t later = 0;

  if (damage & ZNA_VIEW_DAMAGE_TEXTURE &&
      (absent || zna_base_unit_is_sending(unit))) {
    // a window's new size waits for the picture of that size
    if (!absent && (unit->surface_width != view->surface->current.width ||
                       unit->surface_height != view->surface->current.height))
      return damage;
    later = ZNA_VIEW_DAMAGE_TEXTURE;
    damage &= ~later;
    if (damage == 0) return later;
  }

  if (damage & ZNA_VIEW_DAMAGE_TEXTURE) {
    zna_base_unit_read_picture(unit, view->picture);
    znr_gl_sampler_parameter_i(
        unit->sampler0, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    znr_gl_sampler_parameter_i(
        unit->sampler0, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  }

  if (damage & ZNA_VIEW_DAMAGE_GEOMETRY) {
    zna_view_frame_commit(self);

    struct znr_gl_base_technique *technique = unit->technique;
    mat4 local_model = GLM_MAT4_IDENTITY_INIT;
    zna_view_appear_transform(view, local_model);
    float appear = view->floating.appear;
    float curve_center = view->geometry.size[0] / 2.f;
    float curve_radius = zn_view_get_curve_radius(view);

    znr_gl_base_technique_gl_uniform_matrix(
        technique, 0, "local_model", 4, 4, 1, false, local_model[0]);
    zna_base_unit_place_picture(unit, view->geometry.size);
    znr_gl_base_technique_gl_uniform_vector(technique, 0, "curve_center",
        ZWN_GL_BASE_TECHNIQUE_UNIFORM_VARIABLE_TYPE_FLOAT, 1, 1, &curve_center);
    znr_gl_base_technique_gl_uniform_vector(technique, 0, "curve_radius",
        ZWN_GL_BASE_TECHNIQUE_UNIFORM_VARIABLE_TYPE_FLOAT, 1, 1, &curve_radius);
    znr_gl_base_technique_gl_uniform_vector(technique, 0, "appear",
        ZWN_GL_BASE_TECHNIQUE_UNIFORM_VARIABLE_TYPE_FLOAT, 1, 1, &appear);
    // where an AI just clicked: x, y in surface pixels from the picture's
    // corner, progress (< 0: none); and how much a bell lights the window up
    struct wlr_box *box = &unit->picture_box;
    float mark[4] = {view->floating.mark[0] - box->x,
        view->floating.mark[1] - box->y, view->floating.mark_progress,
        view->floating.flash};
    znr_gl_base_technique_gl_uniform_vector(technique, 0, "mark",
        ZWN_GL_BASE_TECHNIQUE_UNIFORM_VARIABLE_TYPE_FLOAT, 4, 1, mark);
    // the window in its picture (without the app's own shadow), and its corners
    struct zn_view_floating_layout layout;
    struct wlr_box window;
    zn_view_get_floating_layout(view, &layout);
    view->impl->get_window_geom(view, &window);
    float panel[4] = {window.x - box->x, window.y - box->y,
        window.x + window.width - box->x, window.y + window.height - box->y};
    float corner = layout.panel_radius > 0
                       ? (layout.panel_radius - layout.panel_margin) *
                             view->floating.pixel_per_meter
                       : 0;
    znr_gl_base_technique_gl_uniform_vector(technique, 0, "panel",
        ZWN_GL_BASE_TECHNIQUE_UNIFORM_VARIABLE_TYPE_FLOAT, 4, 1, panel);
    znr_gl_base_technique_gl_uniform_vector(technique, 0, "corner",
        ZWN_GL_BASE_TECHNIQUE_UNIFORM_VARIABLE_TYPE_FLOAT, 1, 1, &corner);
  }

  znr_virtual_object_commit(self->virtual_object);
  return later;
}

float
zna_view_take_room(struct zna_view *self)
{
  int64_t now = zn_server_now_msec();
  int64_t busy = zna_system_get_busy_msec(self->system);
  int64_t sent = self->system->sent_bytes;

  // the part of the time the cable was busy, and was so with this window
  float load = (busy - self->cable.busy_msec) / (now - self->cable.msec + 1.f);
  float own = load * self->base_unit->load_bytes /
              (sent - self->cable.sent_bytes + 1.f);
  self->base_unit->load_bytes = 0;
  self->cable.msec = now;
  self->cable.busy_msec = busy;
  self->cable.sent_bytes = sent;

  if (own < .05f) return INFINITY;
  if (load > .85f) return .5f;
  if (load > .7f) return 1;
  return 1 + (.7f - load) / own;
}

float
zna_view_get_lens(struct zna_view *self)
{
  struct zna_look *look = &self->system->look;
  return look->lens_surface == self->zn_view->surface ? look->factor : 1;
}

/**
 * @param session must not be null
 */
static void
zna_view_setup_renderer_objects(
    struct zna_view *self, struct znr_session *session)
{
  UNUSED(session);
  struct znr_dispatcher *dispatcher = self->system->dispatcher;

  self->virtual_object = znr_virtual_object_create(dispatcher);

  zna_base_unit_setup_renderer_objects(
      self->base_unit, dispatcher, self->virtual_object);

  // after the window, so the window is drawn first and the see-through glass
  // behind it blends with what is already there
  zna_base_unit_setup_renderer_objects(
      self->frame_unit, dispatcher, self->virtual_object);

  self->zn_view->appearance_damage = zna_view_commit(self, UINT32_MAX);
}

static void
zna_view_teardown_renderer_objects(struct zna_view *self)
{
  zna_base_unit_teardown_renderer_objects(self->base_unit);
  zna_base_unit_teardown_renderer_objects(self->frame_unit);

  if (self->virtual_object) {
    znr_virtual_object_destroy(self->virtual_object);
    self->virtual_object = NULL;
  }
}

static void
zna_view_handle_session_created(struct wl_listener *listener, void *data)
{
  UNUSED(data);

  struct zna_view *self =
      zn_container_of(listener, self, session_created_listener);
  struct znr_session *session = self->system->current_session;

  zna_view_setup_renderer_objects(self, session);
}

static void
zna_view_handle_session_destroyed(struct wl_listener *listener, void *data)
{
  UNUSED(data);

  struct zna_view *self =
      zn_container_of(listener, self, session_destroyed_listener);

  zna_view_teardown_renderer_objects(self);
}

struct zna_view *
zna_view_create(struct zn_view *zn_view, struct zna_system *system)
{
  struct zna_view *self;

  self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    goto err;
  }

  self->session_created_listener.notify = zna_view_handle_session_created;
  wl_signal_add(
      &system->events.current_session_created, &self->session_created_listener);

  self->session_destroyed_listener.notify = zna_view_handle_session_destroyed;
  wl_signal_add(&system->events.current_session_destroyed,
      &self->session_destroyed_listener);

  self->zn_view = zn_view;
  self->system = system;
  self->virtual_object = NULL;

  {  // setup base unit
    // a strip of columns, top and bottom of each: {x, y, u, v}
    float vertices[(CURVE_SEGMENTS + 1) * 2][4];
    for (int i = 0; i <= CURVE_SEGMENTS; i++) {
      float x = (float)i / CURVE_SEGMENTS;
      float top[4] = {x, 0, x, 0}, bottom[4] = {x, -1, x, 1};
      memcpy(vertices[i * 2], top, sizeof top);
      memcpy(vertices[i * 2 + 1], bottom, sizeof bottom);
    }

    struct zwnr_mem_storage *vertex_buffer =
        zwnr_mem_storage_create(vertices, sizeof(vertices));

    struct wl_array vertex_attributes;
    wl_array_init(&vertex_attributes);

    struct zna_base_unit_vertex_attribute *vertex_attribute =
        wl_array_add(&vertex_attributes, sizeof *vertex_attribute);
    vertex_attribute->index = 0;
    vertex_attribute->size = 2;
    vertex_attribute->type = GL_FLOAT;
    vertex_attribute->normalized = GL_FALSE;
    vertex_attribute->stride = sizeof(vertices[0]);
    vertex_attribute->offset = 0;

    vertex_attribute =
        wl_array_add(&vertex_attributes, sizeof *vertex_attribute);
    vertex_attribute->index = 1;
    vertex_attribute->size = 2;
    vertex_attribute->type = GL_FLOAT;
    vertex_attribute->normalized = GL_FALSE;
    vertex_attribute->stride = sizeof(vertices[0]);
    vertex_attribute->offset = sizeof(float) * 2;

    union zwnr_gl_base_technique_draw_args draw_args;
    draw_args.arrays.mode = GL_TRIANGLE_STRIP;
    draw_args.arrays.first = 0;
    draw_args.arrays.count = (CURVE_SEGMENTS + 1) * 2;

    self->base_unit = zna_base_unit_create(system, ZNA_SHADER_VIEW_VERTEX,
        ZNA_SHADER_VIEW_FRAGMENT, vertex_buffer, &vertex_attributes, NULL,
        ZWNR_GL_BASE_TECHNIQUE_DRAW_METHOD_ARRAYS, draw_args);

    wl_array_release(&vertex_attributes);

    zwnr_mem_storage_unref(vertex_buffer);
  }

  self->frame_unit = zna_view_frame_create_unit(system);

  struct znr_session *session = self->system->current_session;
  if (session) {
    zna_view_setup_renderer_objects(self, session);
  }

  return self;

err:
  return NULL;
}

void
zna_view_destroy(struct zna_view *self)
{
  if (self->virtual_object) znr_virtual_object_destroy(self->virtual_object);
  zna_base_unit_destroy(self->frame_unit);
  zna_base_unit_destroy(self->base_unit);
  wl_list_remove(&self->session_created_listener.link);
  wl_list_remove(&self->session_destroyed_listener.link);
  free(self);
}
