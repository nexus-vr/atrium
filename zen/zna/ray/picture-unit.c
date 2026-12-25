#include "picture-unit.h"

#include <GLES3/gl32.h>
#include <cglm/affine.h>
#include <cglm/mat4.h>
#include <cglm/vec3.h>
#include <cglm/vec4.h>

#include "tip-unit.h"
#include "zen-common.h"
#include "zen/server.h"
#include "zen/xr-input.h"

#define LIFT 0.004f       // meters between two that would touch
#define SIGN_PIXEL 0.12f  // of a sign beside the dot, in radiuses of the dot
#define SIGN_OFFSET 0.7f  // it starts this far right of and below the middle

/** Its box from the end of the ray, meters, y down: left, top, right, bottom */
static void
zna_ray_picture_get_box(
    struct zn_ray *ray, struct zn_ray_picture *self, vec4 box)
{
  float pixel, offset = 0;
  if (self->pixel_per_meter > 0) {
    pixel = 1.f / self->pixel_per_meter;
  } else {
    float radius = zna_ray_tip_unit_get_radius(ray);
    pixel = SIGN_PIXEL * radius / ray->dot_scale;  // its picture grows itself
    offset = SIGN_OFFSET * radius;
  }
  box[0] = offset + (float)self->x * pixel;
  box[1] = offset + (float)self->y * pixel;
  box[2] = box[0] + (float)self->width * pixel;
  box[3] = box[1] + (float)self->height * pixel;
}

float
zna_ray_picture_get_lift(struct zn_ray *ray, struct zn_ray_picture *self)
{
  // clear of a window that is up to 20 degrees off square to your view
  vec4 box;
  zna_ray_picture_get_box(ray, self, box);
  float lift = 0.36f * glm_vec4_max((vec4){fabsf(box[0]), fabsf(box[1]),
                           fabsf(box[2]), fabsf(box[3])});
  if (self == &ray->sign && ray->drag.texture)
    return glm_max(lift, zna_ray_picture_get_lift(ray, &ray->drag)) + LIFT;
  return lift + LIFT;
}

void
zna_ray_picture_get_place(struct zn_ray *ray, float lift, mat4 place)
{
  struct zn_server *server = zn_server_get_singleton();
  vec3 tip, eyes, right, up, toward;
  versor rotation;
  zn_ray_get_tip(ray, tip);
  if (!zn_xr_input_get_head_pose(server->xr_input, eyes, rotation))
    glm_vec3_copy(ray->origin, eyes);

  glm_vec3_sub(eyes, tip, toward);
  glm_vec3_normalize(toward);
  glm_vec3_crossn((vec3){0, 1, 0}, toward, right);
  glm_vec3_cross(toward, right, up);
  glm_vec3_muladds(toward, lift, tip);

  glm_mat4_identity(place);
  glm_vec3_copy(right, place[0]);
  glm_vec3_copy(up, place[1]);
  glm_vec3_copy(toward, place[2]);
  glm_vec3_copy(tip, place[3]);
}

void
zna_ray_picture_unit_commit(struct zna_ray_picture_unit *self,
    struct zn_ray *ray, struct zn_ray_picture *picture)
{
  struct zna_base_unit *unit = self->base_unit;
  if (!unit->has_renderer_objects || (!picture->texture && !self->shown))
    return;
  self->shown = picture->texture != NULL;

  vec2 size = {0, 0};
  if (self->shown) {
    vec4 box;
    mat4 local_model;
    zna_ray_picture_get_box(ray, picture, box);
    zna_ray_picture_get_place(
        ray, zna_ray_picture_get_lift(ray, picture), local_model);
    glm_translate(local_model, (vec3){box[0], -box[1], 0});
    znr_gl_base_technique_gl_uniform_matrix(
        unit->technique, 0, "local_model", 4, 4, 1, false, local_model[0]);
    size[0] = box[2] - box[0];
    size[1] = box[3] - box[1];
    if (picture->changed) {
      picture->changed = false;
      zna_base_unit_read_wlr_texture(unit, picture->texture);
      znr_gl_sampler_parameter_i(
          unit->sampler0, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      znr_gl_sampler_parameter_i(
          unit->sampler0, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    }
  }
  znr_gl_base_technique_gl_uniform_vector(unit->technique, 0, "size",
      ZWN_GL_BASE_TECHNIQUE_UNIFORM_VARIABLE_TYPE_FLOAT, 2, 1, size);
}

void
zna_ray_picture_unit_setup_renderer_objects(struct zna_ray_picture_unit *self,
    struct znr_dispatcher *dispatcher,
    struct znr_virtual_object *virtual_object)
{
  zna_base_unit_setup_renderer_objects(
      self->base_unit, dispatcher, virtual_object);
  self->shown = true;  // sends its size, also none
}

void
zna_ray_picture_unit_teardown_renderer_objects(
    struct zna_ray_picture_unit *self)
{
  zna_base_unit_teardown_renderer_objects(self->base_unit);
}

struct zna_ray_picture_unit *
zna_ray_picture_unit_create(struct zna_system *system)
{
  struct zna_ray_picture_unit *self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    return NULL;
  }

  float vertices[4][2] = {{0, -1}, {1, -1}, {1, 0}, {0, 0}};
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

  union zwnr_gl_base_technique_draw_args draw_args;
  draw_args.arrays.mode = GL_TRIANGLE_FAN;
  draw_args.arrays.first = 0;
  draw_args.arrays.count = 4;

  self->base_unit = zna_base_unit_create(system, ZNA_SHADER_RAY_PICTURE_VERTEX,
      ZNA_SHADER_RAY_PICTURE_FRAGMENT, vertex_buffer, &vertex_attributes, NULL,
      ZWNR_GL_BASE_TECHNIQUE_DRAW_METHOD_ARRAYS, draw_args);

  wl_array_release(&vertex_attributes);
  zwnr_mem_storage_unref(vertex_buffer);
  return self;
}

void
zna_ray_picture_unit_destroy(struct zna_ray_picture_unit *self)
{
  zna_base_unit_destroy(self->base_unit);
  free(self);
}
