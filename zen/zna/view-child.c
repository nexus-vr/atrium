#include "view-child.h"

#include <GLES3/gl32.h>
#include <cglm/affine.h>
#include <cglm/mat4.h>
#include <string.h>
#include <zen-common.h>

#include "zen/view-child.h"
#include "zen/view.h"

#define CHILD_CURVE_SEGMENTS 16

void
zna_view_child_commit(struct zna_view_child *self, uint32_t damage)
{
  if (!self->base_unit->has_renderer_objects) return;

  struct zn_view_child *child = self->zn_view_child;

  if (damage & ZNA_VIEW_CHILD_DAMAGE_TEXTURE) {
    zna_base_unit_read_picture(self->base_unit, child->picture);
    znr_gl_sampler_parameter_i(
        self->base_unit->sampler0, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    znr_gl_sampler_parameter_i(
        self->base_unit->sampler0, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  }

  if (damage & ZNA_VIEW_CHILD_DAMAGE_GEOMETRY) {
    struct znr_gl_base_technique *technique = self->base_unit->technique;
    mat4 local_model = GLM_MAT4_IDENTITY_INIT;
    glm_mat4_copy(child->geometry.transform, local_model);

    znr_gl_base_technique_gl_uniform_matrix(
        technique, 0, "local_model", 4, 4, 1, false, local_model[0]);
    zna_base_unit_place_picture(self->base_unit, child->geometry.size);
    znr_gl_base_technique_gl_uniform_vector(technique, 0, "curve_center",
        ZWN_GL_BASE_TECHNIQUE_UNIFORM_VARIABLE_TYPE_FLOAT, 1, 1,
        &child->geometry.curve_center);
    znr_gl_base_technique_gl_uniform_vector(technique, 0, "curve_radius",
        ZWN_GL_BASE_TECHNIQUE_UNIFORM_VARIABLE_TYPE_FLOAT, 1, 1,
        &child->geometry.curve_radius);
    float appear = 1.f;  // shares the window shader, which fades by this
    znr_gl_base_technique_gl_uniform_vector(technique, 0, "appear",
        ZWN_GL_BASE_TECHNIQUE_UNIFORM_VARIABLE_TYPE_FLOAT, 1, 1, &appear);
  }

  znr_virtual_object_commit(self->virtual_object);
}

/**
 * @param session must not be null
 */
static void
zna_view_child_setup_renderer_objects(
    struct zna_view_child *self, struct znr_session *session)
{
  UNUSED(session);
  struct znr_dispatcher *dispatcher = self->system->dispatcher;

  self->virtual_object = znr_virtual_object_create(dispatcher);

  zna_base_unit_setup_renderer_objects(
      self->base_unit, dispatcher, self->virtual_object);

  zna_view_child_commit(self, UINT32_MAX);
}

static void
zna_view_child_teardown_renderer_objects(struct zna_view_child *self)
{
  zna_base_unit_teardown_renderer_objects(self->base_unit);

  if (self->virtual_object) {
    znr_virtual_object_destroy(self->virtual_object);
    self->virtual_object = NULL;
  }
}

static void
zna_view_child_handle_session_created(struct wl_listener *listener, void *data)
{
  UNUSED(data);

  struct zna_view_child *self =
      zn_container_of(listener, self, session_created_listener);
  struct znr_session *session = self->system->current_session;

  zna_view_child_setup_renderer_objects(self, session);
}

static void
zna_view_child_handle_session_destroyed(
    struct wl_listener *listener, void *data)
{
  UNUSED(data);

  struct zna_view_child *self =
      zn_container_of(listener, self, session_destroyed_listener);

  zna_view_child_teardown_renderer_objects(self);
}

struct zna_view_child *
zna_view_child_create(
    struct zn_view_child *zn_view_child, struct zna_system *system)
{
  struct zna_view_child *self;

  self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    goto err;
  }

  self->session_created_listener.notify = zna_view_child_handle_session_created;
  wl_signal_add(
      &system->events.current_session_created, &self->session_created_listener);

  self->session_destroyed_listener.notify =
      zna_view_child_handle_session_destroyed;
  wl_signal_add(&system->events.current_session_destroyed,
      &self->session_destroyed_listener);

  self->zn_view_child = zn_view_child;
  self->system = system;
  self->virtual_object = NULL;

  {  // setup base unit
    // a strip of columns, top and bottom of each: {x, y, u, v}
    float vertices[(CHILD_CURVE_SEGMENTS + 1) * 2][4];
    for (int i = 0; i <= CHILD_CURVE_SEGMENTS; i++) {
      float x = (float)i / CHILD_CURVE_SEGMENTS;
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
    draw_args.arrays.count = (CHILD_CURVE_SEGMENTS + 1) * 2;

    self->base_unit = zna_base_unit_create(system, ZNA_SHADER_VIEW_VERTEX,
        ZNA_SHADER_VIEW_FRAGMENT, vertex_buffer, &vertex_attributes, NULL,
        ZWNR_GL_BASE_TECHNIQUE_DRAW_METHOD_ARRAYS, draw_args);

    wl_array_release(&vertex_attributes);

    zwnr_mem_storage_unref(vertex_buffer);
  }

  struct znr_session *session = self->system->current_session;
  if (session) {
    zna_view_child_setup_renderer_objects(self, session);
  }

  return self;

err:
  return NULL;
}

void
zna_view_child_destroy(struct zna_view_child *self)
{
  if (self->virtual_object) znr_virtual_object_destroy(self->virtual_object);
  zna_base_unit_destroy(self->base_unit);
  wl_list_remove(&self->session_created_listener.link);
  wl_list_remove(&self->session_destroyed_listener.link);
  free(self);
}
