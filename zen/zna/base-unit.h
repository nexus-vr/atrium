#pragma once

#include <cairo.h>
#include <cglm/types.h>
#include <pixman.h>
#include <wayland-server-core.h>
#include <wlr/render/wlr_texture.h>
#include <wlr/util/box.h>
#include <zwnr/gl-base-technique.h>
#include <zwnr/mem-storage.h>

#include "shader-inventory.h"
#include "system.h"
#include "zen/renderer/gl-base-technique.h"
#include "zen/renderer/gl-buffer.h"
#include "zen/renderer/gl-program.h"
#include "zen/renderer/gl-shader.h"
#include "zen/renderer/gl-vertex-array.h"
#include "zen/renderer/rendering-unit.h"
#include "zen/renderer/virtual-object.h"

struct zn_picture;

struct zna_base_unit_vertex_attribute {
  uint32_t index;
  int32_t size;
  uint32_t type;
  bool normalized;
  int32_t stride;
  uint32_t offset;
};

struct zna_base_unit {
  struct zna_system *system;

  bool has_renderer_objects;
  struct znr_virtual_object *virtual_object;  // its owner's
  struct znr_rendering_unit *rendering_unit;
  struct znr_gl_base_technique *technique;
  struct znr_gl_buffer *vertex_buffer;
  struct znr_gl_buffer *element_array_buffer;
  struct znr_gl_vertex_array *vertex_array;
  struct znr_gl_program *program;
  struct znr_gl_texture *texture0;
  struct znr_gl_sampler *sampler0;
  bool has_texture_data;
  uint32_t texture_width, texture_height;  // of the image on the headset

  // of the last picture sent (zna_base_unit_read_picture)
  struct wlr_surface *surface;              // only to compare: may be gone
  struct wlr_box picture_box;               // as in zn_picture
  int32_t surface_width, surface_height;    // surface pixels
  size_t sent_bytes;
  int64_t sent_msec;
  size_t load_bytes;  // sent since the last zna_view_take_room

  struct wl_listener look_changed_listener;
  bool has_lens;

  enum zna_shader_name vertex_shader;
  enum zna_shader_name fragment_shader;

  struct zwnr_mem_storage *vertex_buffer_storage;
  struct zwnr_mem_storage *element_array_buffer_storage;  // nullable

  struct wl_array vertex_attributes;  // struct zna_base_unit_vertex_attribute

  enum zwnr_gl_base_technique_draw_method draw_method;
  union zwnr_gl_base_technique_draw_args draw_args;
};

void zna_base_unit_read_cairo_surface(
    struct zna_base_unit *self, cairo_surface_t *surface);

void zna_base_unit_read_wlr_texture(
    struct zna_base_unit *self, struct wlr_texture *texture);

/**
 * Sends only `damage` (texture pixels) of the texture when the headset
 * already has an image of the same size; otherwise sends all of it.
 * @param damage nullable: everything changed
 */
void zna_base_unit_read_wlr_texture_damage(struct zna_base_unit *self,
    struct wlr_texture *texture, pixman_region32_t *damage);

/** Sends what has changed in a window's or popup's picture. */
void zna_base_unit_read_picture(
    struct zna_base_unit *self, struct zn_picture *picture);

/**
 * Whether its last picture is still on its way to the headset. A window sends
 * no other until then: what comes after them, like where you carry a window,
 * would be late by all that are under way.
 */
bool zna_base_unit_is_sending(struct zna_base_unit *self);

/**
 * Says where the picture that was sent last goes: it can reach outside its
 * surface.
 * @param surface_size the size of the surface in meters
 */
void zna_base_unit_place_picture(
    struct zna_base_unit *self, vec2 surface_size);

void zna_base_unit_setup_renderer_objects(struct zna_base_unit *self,
    struct znr_dispatcher *dispatcher,
    struct znr_virtual_object *virtual_object);

void zna_base_unit_teardown_renderer_objects(struct zna_base_unit *self);

struct zna_base_unit *zna_base_unit_create(struct zna_system *system,
    enum zna_shader_name vertex_shader, enum zna_shader_name fragment_shader,
    struct zwnr_mem_storage *vertex_buffer, struct wl_array *vertex_attributes,
    struct zwnr_mem_storage *element_array_buffer /* nullable */,
    enum zwnr_gl_base_technique_draw_method draw_method,
    union zwnr_gl_base_technique_draw_args draw_args);

void zna_base_unit_destroy(struct zna_base_unit *self);
