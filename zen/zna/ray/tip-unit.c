#include "tip-unit.h"

#include <GLES3/gl32.h>
#include <cglm/affine.h>
#include <cglm/mat4.h>
#include <cglm/vec2.h>
#include <cglm/vec3.h>

#include "picture-unit.h"
#include "zen-common.h"

/**
 * The pointer dot (Atrium): a flat disc at the ray's tip, facing back along the
 * ray, a dark centre in a white ring (see ray-dot.frag). Local units: the rim
 * is at radius 1; zna_ray_tip_unit_commit scales it with the distance so it
 * looks the same size near and far.
 */

#define SEGMENTS 64
#define DOT_ANGULAR_RADIUS 0.0085f  // radius per meter of ray
#define DOT_MIN_RADIUS 0.006f
#define DOT_MAX_RADIUS 0.035f
#define DOT_LIFT 0.004f  // toward the controller, clear of the surface

static const int32_t vertex_count = SEGMENTS + 1;
static const int32_t element_count = 3 * SEGMENTS;

struct zna_ray_tip_unit_vertex {
  vec3 position;
};

static void
construct_vertices(struct zna_ray_tip_unit_vertex *vertices)
{
  vertices[0].position[0] = 0;
  vertices[0].position[1] = 0;
  vertices[0].position[2] = 0;
  for (int i = 0; i < SEGMENTS; i++) {
    float theta = 2.f * M_PIf * (float)i / (float)SEGMENTS;
    vertices[i + 1].position[0] = cosf(theta);
    vertices[i + 1].position[1] = sinf(theta);
    vertices[i + 1].position[2] = 0;
  }
}

static void
construct_elements(short *elements)
{
  for (int i = 0; i < SEGMENTS; i++) {
    elements[3 * i] = 0;
    elements[3 * i + 1] = (short)(i + 1);
    elements[3 * i + 2] = (short)((i + 1) % SEGMENTS + 1);
  }
}

float
zna_ray_tip_unit_get_radius(struct zn_ray *ray)
{
  return ray->dot_scale * glm_clamp(DOT_ANGULAR_RADIUS * ray->length,
                              DOT_MIN_RADIUS, DOT_MAX_RADIUS);
}

void
zna_ray_tip_unit_commit(struct zna_ray_tip_unit *self, struct zn_ray *ray)
{
  if (!self->base_unit->has_renderer_objects) return;

  mat4 local_model = GLM_MAT4_IDENTITY_INIT;

  if (ray->drag.texture) {
    // what you drag floats in front of the windows, the dot in front of that
    zna_ray_picture_get_place(ray,
        zna_ray_picture_get_lift(ray, &ray->drag) + DOT_LIFT, local_model);
  } else {
    glm_translate(local_model, ray->origin);
    glm_rotate_y(local_model, atan2(-ray->direction[0], -ray->direction[2]),
        local_model);
    glm_rotate_x(local_model, asinf(ray->direction[1]), local_model);
    glm_translate_z(local_model, -(ray->length - DOT_LIFT));
  }
  glm_scale_uni(local_model, zna_ray_tip_unit_get_radius(ray));

  znr_gl_base_technique_gl_uniform_matrix(self->base_unit->technique, 0,
      "local_model", 4, 4, 1, false, local_model[0]);
  znr_gl_base_technique_gl_uniform_vector(self->base_unit->technique, 0, "ring",
      ZWN_GL_BASE_TECHNIQUE_UNIFORM_VARIABLE_TYPE_FLOAT, 1, 1, &ray->ring);
}

void
zna_ray_tip_unit_setup_renderer_objects(struct zna_ray_tip_unit *self,
    struct znr_dispatcher *dispatcher,
    struct znr_virtual_object *virtual_object)
{
  zna_base_unit_setup_renderer_objects(
      self->base_unit, dispatcher, virtual_object);
}

void
zna_ray_tip_unit_teardown_renderer_objects(struct zna_ray_tip_unit *self)
{
  zna_base_unit_teardown_renderer_objects(self->base_unit);
}

struct zna_ray_tip_unit *
zna_ray_tip_unit_create(struct zna_system *system)
{
  struct zna_ray_tip_unit *self;
  struct zna_ray_tip_unit_vertex vertices[vertex_count];
  short elements[element_count];

  self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    goto err;
  }

  construct_vertices(vertices);
  construct_elements(elements);

  struct zwnr_mem_storage *vertex_buffer =
      zwnr_mem_storage_create(vertices, sizeof(vertices));

  struct zwnr_mem_storage *element_array_buffer =
      zwnr_mem_storage_create(elements, sizeof(elements));

  struct wl_array vertex_attributes;
  wl_array_init(&vertex_attributes);

  struct zna_base_unit_vertex_attribute *vertex_attribute;

  vertex_attribute = wl_array_add(&vertex_attributes, sizeof *vertex_attribute);
  vertex_attribute->index = 0;
  vertex_attribute->size = 3;
  vertex_attribute->type = GL_FLOAT;
  vertex_attribute->normalized = GL_FALSE;
  vertex_attribute->stride = sizeof(struct zna_ray_tip_unit_vertex);
  vertex_attribute->offset = 0;

  union zwnr_gl_base_technique_draw_args draw_args;
  draw_args.elements.mode = GL_TRIANGLES;
  draw_args.elements.type = GL_UNSIGNED_SHORT;
  draw_args.elements.offset = 0;
  draw_args.elements.count = element_count;

  self->base_unit = zna_base_unit_create(system, ZNA_SHADER_RAY_DOT_VERTEX,
      ZNA_SHADER_RAY_DOT_FRAGMENT, vertex_buffer, &vertex_attributes,
      element_array_buffer, ZWNR_GL_BASE_TECHNIQUE_DRAW_METHOD_ELEMENTS,
      draw_args);

  wl_array_release(&vertex_attributes);

  zwnr_mem_storage_unref(vertex_buffer);
  zwnr_mem_storage_unref(element_array_buffer);

  return self;

err:
  return NULL;
}

void
zna_ray_tip_unit_destroy(struct zna_ray_tip_unit *self)
{
  zna_base_unit_destroy(self->base_unit);
  free(self);
}
