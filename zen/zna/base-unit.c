#include "base-unit.h"

#include <GL/glew.h>
#include <cglm/vec4.h>
#include <endian.h>
#include <stdio.h>
#include <zen-common.h>
#include <zwnr/gl-sampler.h>

#include "zen/compose.h"
#include "zen/server.h"
#include "zen/wlr/render/glew.h"

struct zna_base_unit_cairo_argb {
#if __BYTE_ORDER == __LITTLE_ENDIAN
  uint8_t b, g, r, a;
#elif __BYTE_ORDER == __BIG_ENDIAN
  uint8_t a, r, g, b;
#endif
};

struct zna_base_unit_gl_rgba {
  uint8_t r, g, b, a;
};

static void
zna_base_unit_copy_cairo_argb32_to_gl_rgba32(
    struct zna_base_unit_cairo_argb *argb, struct zna_base_unit_gl_rgba *rgba,
    int count)
{
  for (int i = 0; i < count; i++) {
    rgba->a = argb->a;
    rgba->r = argb->r;
    rgba->g = argb->g;
    rgba->b = argb->b;
    rgba++;
    argb++;
  }
}

void
zna_base_unit_read_cairo_surface(
    struct zna_base_unit *self, cairo_surface_t *surface)
{
  struct zwnr_mem_storage *storage;

  if (!self->has_renderer_objects) return;

  cairo_format_t format = cairo_image_surface_get_format(surface);
  int width = cairo_image_surface_get_width(surface);
  int height = cairo_image_surface_get_height(surface);
  int stride = cairo_image_surface_get_stride(surface);
  void *data = cairo_image_surface_get_data(surface);
  GLenum gl_format, gl_internal_format, gl_type;

  if (format == CAIRO_FORMAT_ARGB32 || format == CAIRO_FORMAT_RGB24) {
    gl_format = GL_RGBA;
    gl_internal_format = GL_RGBA;
    gl_type = GL_UNSIGNED_BYTE;
  } else {
    zn_assert(false, "Invalid cairo format: %d", format);
    return;
  }

  storage = zwnr_mem_storage_create(NULL, stride * height);
  zna_base_unit_copy_cairo_argb32_to_gl_rgba32(
      data, storage->data, width * height);

  if (self->has_texture_data == false) {
    self->has_texture_data = true;
    znr_gl_base_technique_bind_texture(
        self->technique, 0, "", self->texture0, GL_TEXTURE_2D, self->sampler0);
  }

  znr_gl_texture_image_2d(self->texture0, GL_TEXTURE_2D, 0, gl_internal_format,
      width, height, 0, gl_format, gl_type, storage);

  zwnr_mem_storage_unref(storage);
}

// More changed parts than this go as one: each is a message of its own
#define MAX_PARTS 8

// Nobody needs to wait for less than this: it takes a millisecond or two
#define SMALL_PICTURE (64 * 1024)

void
zna_base_unit_read_wlr_texture_damage(struct zna_base_unit *self,
    struct wlr_texture *texture, pixman_region32_t *damage)
{
  if (!self->has_renderer_objects || texture == NULL) return;

  if (!zn_assert(wlr_texture_is_glew(texture), "glew renderer is required")) {
    return;
  }

  // The whole image unless the headset already has one of this size and only
  // part of it changed. No mipmaps: rebuilding them for the whole image on
  // every change kept the headset's GPU busy, and windows are close enough
  // not to need them.
  pixman_box32_t whole = {0, 0, texture->width, texture->height};
  pixman_box32_t *parts = &whole;
  int count = 1;
  bool partial = damage != NULL && self->has_texture_data &&
                 self->texture_width == texture->width &&
                 self->texture_height == texture->height;
  if (partial) {
    pixman_region32_intersect_rect(
        damage, damage, 0, 0, texture->width, texture->height);
    parts = pixman_region32_rectangles(damage, &count);
    if (count > MAX_PARTS) {
      parts = pixman_region32_extents(damage);
      count = 1;
    }
  }

  if (count == 0) return;

  self->sent_bytes = 0;
  self->sent_msec = zn_server_now_msec();
  for (int i = 0; i < count; i++) {
    int32_t width = parts[i].x2 - parts[i].x1;
    int32_t height = parts[i].y2 - parts[i].y1;
    struct zwnr_mem_storage *storage =
        zwnr_mem_storage_create(NULL, 4 * width * height);

    // rows are read in the texture's own order, which is also how they are
    // written on the headset, so the offsets match
    if (!wlr_glew_texture_read(texture, parts[i].x1, parts[i].y1, width,
            height, storage->data)) {
      zwnr_mem_storage_unref(storage);
      return;
    }

    if (self->has_texture_data == false) {
      self->has_texture_data = true;
      znr_gl_base_technique_bind_texture(self->technique, 0, "", self->texture0,
          GL_TEXTURE_2D, self->sampler0);
    }

    if (partial) {
      znr_gl_texture_sub_image_2d(self->texture0, GL_TEXTURE_2D, 0,
          parts[i].x1, parts[i].y1, width, height, GL_RGBA, GL_UNSIGNED_BYTE,
          storage);
    } else {
      znr_gl_texture_image_2d(self->texture0, GL_TEXTURE_2D, 0, GL_RGBA, width,
          height, 0, GL_RGBA, GL_UNSIGNED_BYTE, storage);
      self->texture_width = width;
      self->texture_height = height;
    }
    self->sent_bytes += storage->size;

    zwnr_mem_storage_unref(storage);
  }
  if (self->sent_bytes > SMALL_PICTURE) {
    self->load_bytes += self->sent_bytes;
    zna_system_note_sent(self->system, self->sent_bytes, self->sent_msec);
  }
}

void
zna_base_unit_read_picture(
    struct zna_base_unit *self, struct zn_picture *picture)
{
  if (!self->has_renderer_objects) return;
  zna_base_unit_read_wlr_texture_damage(
      self, zn_picture_update(picture), &picture->damage);
  pixman_region32_clear(&picture->damage);
  self->picture_box = picture->box;
  self->surface = picture->surface;
  self->surface_width = picture->surface->current.width;
  self->surface_height = picture->surface->current.height;
}

bool
zna_base_unit_is_sending(struct zna_base_unit *self)
{
  return self->sent_bytes > SMALL_PICTURE &&
         !zna_system_has_arrived(self->system, self->sent_msec);
}

void
zna_base_unit_place_picture(struct zna_base_unit *self, vec2 surface_size)
{
  if (self->surface_width <= 0 || self->surface_height <= 0) return;

  // meters of one surface pixel
  struct wlr_box *box = &self->picture_box;
  float x = surface_size[0] / self->surface_width;
  float y = surface_size[1] / self->surface_height;
  vec2 size = {box->width * x, box->height * y};
  vec2 offset = {box->x * x, -box->y * y};
  vec2 surface_px = {box->width, box->height};
  znr_gl_base_technique_gl_uniform_vector(self->technique, 0, "size",
      ZWN_GL_BASE_TECHNIQUE_UNIFORM_VARIABLE_TYPE_FLOAT, 2, 1, size);
  znr_gl_base_technique_gl_uniform_vector(self->technique, 0, "offset",
      ZWN_GL_BASE_TECHNIQUE_UNIFORM_VARIABLE_TYPE_FLOAT, 2, 1, offset);
  znr_gl_base_technique_gl_uniform_vector(self->technique, 0, "surface_px",
      ZWN_GL_BASE_TECHNIQUE_UNIFORM_VARIABLE_TYPE_FLOAT, 2, 1, surface_px);
}

void
zna_base_unit_read_wlr_texture(
    struct zna_base_unit *self, struct wlr_texture *texture)
{
  zna_base_unit_read_wlr_texture_damage(self, texture, NULL);
}

// How much further from the colour around them letters are with ZNA_LOOK_CONTRAST
#define LETTER_CONTRAST 1.f

/** Night light, filters and the lens (zna/look.c). */
static void
zna_base_unit_send_look(struct zna_base_unit *self)
{
  struct zna_look *look = &self->system->look;
  struct wlr_box *box = &self->picture_box;
  vec4 lens = {look->lens[0] - box->x, look->lens[1] - box->y, look->lens[2],
      look->lens[3]};
  self->has_lens = self->surface && self->surface == look->lens_surface;
  if (!self->has_lens) glm_vec4_zero(lens);

  float contrast = look->filter == ZNA_LOOK_CONTRAST ? LETTER_CONTRAST : 0;

  znr_gl_base_technique_gl_uniform_matrix(
      self->technique, 0, "look", 4, 4, 1, false, look->colours[0]);
  znr_gl_base_technique_gl_uniform_vector(self->technique, 0, "contrast",
      ZWN_GL_BASE_TECHNIQUE_UNIFORM_VARIABLE_TYPE_FLOAT, 1, 1, &contrast);
  znr_gl_base_technique_gl_uniform_vector(self->technique, 0, "lens",
      ZWN_GL_BASE_TECHNIQUE_UNIFORM_VARIABLE_TYPE_FLOAT, 4, 1, lens);
}

static void
zna_base_unit_handle_look_changed(struct wl_listener *listener, void *data)
{
  struct zna_base_unit *self =
      zn_container_of(listener, self, look_changed_listener);
  bool lens_only = data != NULL;
  if (!self->has_renderer_objects) return;
  if (lens_only && !self->has_lens &&
      (!self->surface || self->surface != self->system->look.lens_surface))
    return;
  zna_base_unit_send_look(self);
  znr_virtual_object_commit(self->virtual_object);
}

void
zna_base_unit_setup_renderer_objects(struct zna_base_unit *self,
    struct znr_dispatcher *dispatcher,
    struct znr_virtual_object *virtual_object)
{
  struct znr_gl_shader *vertex_shader, *fragment_shader;

  if (self->has_renderer_objects) return;

  self->virtual_object = virtual_object;
  self->rendering_unit = znr_rendering_unit_create(dispatcher, virtual_object);
  self->technique =
      znr_gl_base_technique_create(dispatcher, self->rendering_unit);
  self->vertex_buffer = znr_gl_buffer_create(dispatcher, self->system->display);
  self->vertex_array = znr_gl_vertex_array_create(dispatcher);
  self->program = znr_gl_program_create(dispatcher);
  self->texture0 = znr_gl_texture_create(dispatcher, self->system->display);
  self->sampler0 = znr_gl_sampler_create(dispatcher);

  // program
  vertex_shader = zna_shader_inventory_get(
      self->system->shader_inventory, self->vertex_shader, dispatcher);
  fragment_shader = zna_shader_inventory_get(
      self->system->shader_inventory, self->fragment_shader, dispatcher);

  znr_gl_program_attach_shader(self->program, vertex_shader);
  znr_gl_program_attach_shader(self->program, fragment_shader);
  znr_gl_program_link(self->program);

  // vertex buffer
  znr_gl_buffer_data(self->vertex_buffer, GL_ARRAY_BUFFER,
      self->vertex_buffer_storage, GL_STATIC_DRAW);

  // element array buffer
  if (self->element_array_buffer_storage) {
    self->element_array_buffer =
        znr_gl_buffer_create(dispatcher, self->system->display);
    znr_gl_buffer_data(self->element_array_buffer, GL_ELEMENT_ARRAY_BUFFER,
        self->element_array_buffer_storage, GL_STATIC_DRAW);
  }

  // vertex array
  struct zna_base_unit_vertex_attribute *vertex_attribute;
  wl_array_for_each (vertex_attribute, &self->vertex_attributes) {
    znr_gl_vertex_array_enable_vertex_attrib_array(
        self->vertex_array, vertex_attribute->index);
    znr_gl_vertex_array_vertex_attrib_pointer(self->vertex_array,
        vertex_attribute->index, vertex_attribute->size, vertex_attribute->type,
        vertex_attribute->normalized, vertex_attribute->stride,
        vertex_attribute->offset, self->vertex_buffer);
  }

  // base technique
  znr_gl_base_technique_bind_vertex_array(self->technique, self->vertex_array);
  znr_gl_base_technique_bind_program(self->technique, self->program);

  switch (self->draw_method) {
    case ZWNR_GL_BASE_TECHNIQUE_DRAW_METHOD_ARRAYS:
      znr_gl_base_technique_draw_arrays(self->technique,
          self->draw_args.arrays.mode, self->draw_args.arrays.first,
          self->draw_args.arrays.count);
      break;

    case ZWNR_GL_BASE_TECHNIQUE_DRAW_METHOD_ELEMENTS:
      if (self->element_array_buffer_storage) {
        znr_gl_base_technique_draw_elements(self->technique,
            self->draw_args.elements.mode, self->draw_args.elements.count,
            self->draw_args.elements.type, self->draw_args.elements.offset,
            self->element_array_buffer);
      }
      break;

    case ZWNR_GL_BASE_TECHNIQUE_DRAW_METHOD_NONE:  // fall through
    default:
      break;
  }

  self->has_renderer_objects = true;
  zna_base_unit_send_look(self);
}

void
zna_base_unit_teardown_renderer_objects(struct zna_base_unit *self)
{
  if (!self->has_renderer_objects) return;

  znr_rendering_unit_destroy(self->rendering_unit);
  self->rendering_unit = NULL;
  znr_gl_base_technique_destroy(self->technique);
  self->technique = NULL;
  znr_gl_buffer_destroy(self->vertex_buffer);
  self->vertex_buffer = NULL;
  znr_gl_vertex_array_destroy(self->vertex_array);
  self->vertex_array = NULL;
  znr_gl_program_destroy(self->program);
  self->program = NULL;
  znr_gl_texture_destroy(self->texture0);
  self->texture0 = NULL;
  znr_gl_sampler_destroy(self->sampler0);
  self->sampler0 = NULL;

  if (self->element_array_buffer) {
    znr_gl_buffer_destroy(self->element_array_buffer);
    self->element_array_buffer = NULL;
  }

  self->has_renderer_objects = false;
  self->has_texture_data = false;
  self->sent_bytes = 0;
}

struct zna_base_unit *
zna_base_unit_create(struct zna_system *system,
    enum zna_shader_name vertex_shader, enum zna_shader_name fragment_shader,
    struct zwnr_mem_storage *vertex_buffer, struct wl_array *vertex_attributes,
    struct zwnr_mem_storage *element_array_buffer,
    enum zwnr_gl_base_technique_draw_method draw_method,
    union zwnr_gl_base_technique_draw_args draw_args)
{
  struct zna_base_unit *self;

  self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    goto err;
  }

  self->system = system;
  self->has_renderer_objects = false;
  self->has_texture_data = false;
  self->vertex_shader = vertex_shader;
  self->fragment_shader = fragment_shader;

  self->vertex_buffer_storage = vertex_buffer;
  zwnr_mem_storage_ref(vertex_buffer);

  self->element_array_buffer_storage = element_array_buffer;
  if (element_array_buffer) zwnr_mem_storage_ref(element_array_buffer);

  wl_array_init(&self->vertex_attributes);
  wl_array_copy(&self->vertex_attributes, vertex_attributes);
  self->draw_method = draw_method;
  self->draw_args = draw_args;

  self->look_changed_listener.notify = zna_base_unit_handle_look_changed;
  wl_signal_add(&system->events.look_changed, &self->look_changed_listener);

  return self;

err:
  return NULL;
}

void
zna_base_unit_destroy(struct zna_base_unit *self)
{
  wl_list_remove(&self->look_changed_listener.link);
  if (self->rendering_unit) znr_rendering_unit_destroy(self->rendering_unit);
  if (self->technique) znr_gl_base_technique_destroy(self->technique);
  if (self->vertex_buffer) znr_gl_buffer_destroy(self->vertex_buffer);
  if (self->vertex_array) znr_gl_vertex_array_destroy(self->vertex_array);
  if (self->program) znr_gl_program_destroy(self->program);
  if (self->texture0) znr_gl_texture_destroy(self->texture0);
  if (self->sampler0) znr_gl_sampler_destroy(self->sampler0);

  if (self->element_array_buffer_storage)
    zwnr_mem_storage_unref(self->element_array_buffer_storage);

  zwnr_mem_storage_unref(self->vertex_buffer_storage);
  wl_array_release(&self->vertex_attributes);

  free(self);
}
