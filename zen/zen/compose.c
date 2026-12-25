#include "zen/compose.h"

#include <GL/glew.h>
#include <drm_fourcc.h>
#include <math.h>
#include <string.h>
#include <wlr/render/allocator.h>
#include <wlr/render/drm_format_set.h>
#include <wlr/types/wlr_matrix.h>
#include <wlr/util/region.h>
#include <zen-common.h>

#include "protocols/picture.h"
#include "zen/server.h"
#include "zen/wlr/render/egl.h"
#include "zen/wlr/render/glew.h"

// How far a part may stick out of its window. Apps park what they don't want
// seen far away, and that must not make the picture huge.
#define MAX_OVERHANG 1024
#define MAX_SIZE 8192
// A small video blown up to fill a window is sent small, but not smaller than
// this: the edges around it would blur
#define MIN_SCALE 0.5f
#define MAX_DIRTY_RECTS 32

/** One surface of the picture. */
struct zn_picture_part {
  struct zn_picture *picture;
  struct wlr_subsurface *subsurface;  // null: the window's own surface
  struct wl_list link;                // zn_picture.part_list

  struct wl_listener commit_listener;
  struct wl_listener new_subsurface_listener;
  struct wl_listener map_listener;
  struct wl_listener unmap_listener;
  struct wl_listener destroy_listener;
};

static void zn_picture_add_part(
    struct zn_picture *self, struct wlr_subsurface *subsurface);

/** Adds to a region, which stays simple while nobody is there to clear it. */
static void
zn_picture_add_region(pixman_region32_t *region, pixman_region32_t *added)
{
  pixman_region32_union(region, region, added);
  if (pixman_region32_n_rects(region) > MAX_DIRTY_RECTS) {
    pixman_box32_t all = *pixman_region32_extents(region);
    pixman_region32_union_rect(
        region, region, all.x1, all.y1, all.x2 - all.x1, all.y2 - all.y1);
  }
}

static void
zn_picture_handle_idle(void *data)
{
  struct zn_picture *self = data;
  self->idle = NULL;
  pixman_region32_t region = self->news;
  pixman_region32_init(&self->news);
  self->changed(self->user_data, &region);
  pixman_region32_fini(&region);
}

/** @param region in the part's surface pixels; it is moved */
static void
zn_picture_part_add_dirty(
    struct zn_picture_part *self, pixman_region32_t *region)
{
  struct zn_picture *picture = self->picture;
  struct wlr_subsurface *subsurface = self->subsurface;
  while (subsurface) {
    pixman_region32_translate(
        region, subsurface->current.x, subsurface->current.y);
    struct wlr_surface *parent = subsurface->parent;
    subsurface = parent && wlr_surface_is_subsurface(parent)
                     ? wlr_subsurface_from_wlr_surface(parent)
                     : NULL;
  }
  zn_picture_add_region(&picture->dirty, region);
  picture->serial++;

  if (self->subsurface == NULL) return;
  zn_picture_add_region(&picture->news, region);
  // Not at once: an app changes several surfaces in one go, each with an
  // event of its own, and nobody should see half of a change.
  if (picture->idle == NULL) {
    picture->idle = wl_event_loop_add_idle(
        zn_server_get_singleton()->loop, zn_picture_handle_idle, picture);
  }
}

static void
zn_picture_part_add_dirty_whole(struct zn_picture_part *self)
{
  struct wlr_surface *surface = self->subsurface->surface;
  pixman_region32_t region;
  pixman_region32_init_rect(
      &region, 0, 0, surface->current.width, surface->current.height);
  zn_picture_part_add_dirty(self, &region);
  pixman_region32_fini(&region);
}

/** How many pixels of its image a surface has for one of its own. */
static void
zn_picture_get_density(struct wlr_surface *surface, float *x, float *y)
{
  struct wlr_fbox source;
  wlr_surface_get_buffer_source_box(surface, &source);
  bool turned = surface->current.transform & WL_OUTPUT_TRANSFORM_90;
  *x = (turned ? source.height : source.width) / surface->current.width;
  *y = (turned ? source.width : source.height) / surface->current.height;
}

static void
zn_picture_part_handle_commit(struct wl_listener *listener, void *data)
{
  struct zn_picture_part *self =
      zn_container_of(listener, self, commit_listener);
  struct zn_picture *picture = self->picture;
  struct wlr_surface *surface = data;

  if (self->subsurface == NULL) {
    zn_picture_add_region(&picture->own_dirty, &surface->buffer_damage);
  } else if (!self->subsurface->mapped) {
    return;
  }

  pixman_region32_t damage;
  pixman_region32_init(&damage);
  wlr_surface_get_effective_damage(surface, &damage);
  if (pixman_region32_not_empty(&damage)) {
    if (surface->current.viewport.has_dst) {
      // stretched, one pixel of the image shows in its neighbours too
      float x, y;
      zn_picture_get_density(surface, &x, &y);
      wlr_region_expand(&damage, &damage, ceilf(1.f / fminf(x, y)));
    }
    zn_picture_part_add_dirty(self, &damage);
  }
  pixman_region32_fini(&damage);
}

static void
zn_picture_part_handle_new_subsurface(struct wl_listener *listener, void *data)
{
  struct zn_picture_part *self =
      zn_container_of(listener, self, new_subsurface_listener);
  zn_picture_add_part(self->picture, data);
}

static void
zn_picture_part_handle_map(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_picture_part *self = zn_container_of(listener, self, map_listener);
  zn_picture_part_add_dirty_whole(self);
}

static void
zn_picture_part_handle_unmap(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_picture_part *self =
      zn_container_of(listener, self, unmap_listener);
  zn_picture_part_add_dirty_whole(self);
}

static void
zn_picture_part_destroy(struct zn_picture_part *self)
{
  wl_list_remove(&self->commit_listener.link);
  wl_list_remove(&self->new_subsurface_listener.link);
  wl_list_remove(&self->map_listener.link);
  wl_list_remove(&self->unmap_listener.link);
  wl_list_remove(&self->destroy_listener.link);
  wl_list_remove(&self->link);
  free(self);
}

static void
zn_picture_part_handle_destroy(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_picture_part *self =
      zn_container_of(listener, self, destroy_listener);
  zn_picture_part_destroy(self);
}

/** @param subsurface null: the window's own surface */
static void
zn_picture_add_part(struct zn_picture *self, struct wlr_subsurface *subsurface)
{
  struct wlr_surface *surface =
      subsurface ? subsurface->surface : self->surface;
  struct zn_picture_part *part = zalloc(sizeof *part);
  if (part == NULL) {
    zn_error("Failed to allocate memory");
    return;
  }
  part->picture = self;
  part->subsurface = subsurface;
  wl_list_insert(&self->part_list, &part->link);

  part->commit_listener.notify = zn_picture_part_handle_commit;
  wl_signal_add(&surface->events.commit, &part->commit_listener);
  part->new_subsurface_listener.notify = zn_picture_part_handle_new_subsurface;
  wl_signal_add(
      &surface->events.new_subsurface, &part->new_subsurface_listener);

  part->map_listener.notify = zn_picture_part_handle_map;
  wl_list_init(&part->map_listener.link);
  part->unmap_listener.notify = zn_picture_part_handle_unmap;
  wl_list_init(&part->unmap_listener.link);
  part->destroy_listener.notify = zn_picture_part_handle_destroy;
  wl_list_init(&part->destroy_listener.link);
  if (subsurface) {
    wl_signal_add(&subsurface->events.map, &part->map_listener);
    wl_signal_add(&subsurface->events.unmap, &part->unmap_listener);
    wl_signal_add(&subsurface->events.destroy, &part->destroy_listener);
    if (subsurface->mapped) zn_picture_part_add_dirty_whole(part);
  }

  // those it already has
  struct wlr_subsurface *child;
  wl_list_for_each (child, &surface->current.subsurfaces_below, current.link) {
    if (child->added) zn_picture_add_part(self, child);
  }
  wl_list_for_each (child, &surface->current.subsurfaces_above, current.link) {
    if (child->added) zn_picture_add_part(self, child);
  }
}

static bool
zn_picture_has_mapped(struct wl_list *subsurfaces)
{
  struct wlr_subsurface *subsurface;
  wl_list_for_each (subsurface, subsurfaces, current.link) {
    if (subsurface->mapped) return true;
  }
  return false;
}

/** The surface's own image is the picture, as it is. */
static bool
zn_picture_is_plain(struct zn_picture *self, struct wlr_texture *own)
{
  struct wlr_surface *surface = self->surface;
  if (zn_picture_has_mapped(&surface->current.subsurfaces_below) ||
      zn_picture_has_mapped(&surface->current.subsurfaces_above) ||
      surface->current.transform != WL_OUTPUT_TRANSFORM_NORMAL)
    return false;

  // images straight from a video decoder can be drawn, but not read
  struct wlr_glew_texture_attribs attribs;
  wlr_glew_texture_get_attribs(own, &attribs);
  if (attribs.target != GL_TEXTURE_2D) return false;

  // an app's own choice to draw finer than it was asked to is respected, unless
  // that is too much for the cable
  if (!surface->current.viewport.has_src &&
      !surface->current.viewport.has_dst && self->max_scale >= 1)
    return true;

  // only a part of its image, or a larger one than is worth sending
  struct wlr_fbox source;
  wlr_surface_get_buffer_source_box(surface, &source);
  return source.x == 0 && source.y == 0 && source.width == own->width &&
         source.height == own->height &&
         own->width <= ceilf(surface->current.width * self->max_scale) &&
         own->height <= ceilf(surface->current.height * self->max_scale);
}

void
zn_compose_surface(struct wlr_renderer *renderer, struct wlr_surface *surface,
    const struct wlr_box *box, const float projection[static 9],
    pixman_region32_t *damage,
    void (*scissor)(void *user_data, pixman_box32_t *rect), void *user_data)
{
  struct wlr_texture *texture = wlr_surface_get_texture(surface);
  if (texture == NULL || wlr_box_empty(box)) return;

  pixman_region32_t region;
  pixman_region32_init(&region);
  pixman_region32_intersect_rect(
      &region, damage, box->x, box->y, box->width, box->height);

  struct wlr_fbox source;
  wlr_surface_get_buffer_source_box(surface, &source);
  float matrix[9];
  wlr_matrix_project_box(matrix, box,
      wlr_output_transform_invert(surface->current.transform), 0, projection);

  int count;
  pixman_box32_t *rects = pixman_region32_rectangles(&region, &count);
  for (int i = 0; i < count; i++) {
    scissor(user_data, &rects[i]);
    wlr_render_subtexture_with_matrix(renderer, texture, &source, matrix, 1.f);
  }
  pixman_region32_fini(&region);
}

struct zn_picture_drawing {
  struct wlr_renderer *renderer;
  struct wlr_box *box;  // zn_picture.box
  float scale;          // image pixels per surface pixel
  pixman_region32_t *damage;
};

static void
zn_picture_drawing_scissor(void *user_data, pixman_box32_t *rect)
{
  struct zn_picture_drawing *self = user_data;
  struct wlr_box box = {
      rect->x1, rect->y1, rect->x2 - rect->x1, rect->y2 - rect->y1};
  wlr_renderer_scissor(self->renderer, &box);
}

static void
zn_picture_draw_surface(struct wlr_surface *surface, int sx, int sy, void *data)
{
  struct zn_picture_drawing *self = data;
  float scale = self->scale;
  float identity[9];
  wlr_matrix_identity(identity);

  // the edges are rounded, not the size: neighbours leave no gap
  int x = sx - self->box->x, y = sy - self->box->y;
  struct wlr_box box = {.x = lroundf(x * scale), .y = lroundf(y * scale)};
  box.width = lroundf((x + surface->current.width) * scale) - box.x;
  box.height = lroundf((y + surface->current.height) * scale) - box.y;
  zn_compose_surface(self->renderer, surface, &box, identity, self->damage,
      zn_picture_drawing_scissor, self);
}

static void
zn_picture_find_density(struct wlr_surface *surface, int sx, int sy, void *data)
{
  UNUSED(sx);
  UNUSED(sy);
  float *density = data, x, y;
  if (!wlr_surface_has_buffer(surface)) return;
  zn_picture_get_density(surface, &x, &y);
  *density = fmaxf(*density, fmaxf(x, y));
}

static void
zn_picture_release_buffer(struct zn_picture *self)
{
  if (self->buffer == NULL) return;
  if (self->texture) wlr_texture_destroy(self->texture);
  self->texture = NULL;
  wlr_buffer_drop(self->buffer);
  self->buffer = NULL;
}

/** Draws what is dirty of all the parts into one image. */
static bool
zn_picture_compose(struct zn_picture *self)
{
  struct zn_server *server = zn_server_get_singleton();
  struct wlr_surface *surface = self->surface;

  // as sharp as its sharpest part, if that is worth it
  float scale = MIN_SCALE;
  wlr_surface_for_each_surface(surface, zn_picture_find_density, &scale);
  scale = fminf(scale, self->max_scale);

  struct wlr_box box, limits = {-MAX_OVERHANG, -MAX_OVERHANG,
                          surface->current.width + 2 * MAX_OVERHANG,
                          surface->current.height + 2 * MAX_OVERHANG};
  wlr_surface_get_extends(surface, &box);
  wlr_box_intersection(&box, &box, &limits);
  int width = lroundf(box.width * scale), height = lroundf(box.height * scale);
  if (width <= 0 || height <= 0 || width > MAX_SIZE || height > MAX_SIZE)
    return false;

  if (self->buffer && (self->buffer->width != width ||
                          self->buffer->height != height))
    zn_picture_release_buffer(self);
  bool whole = self->buffer == NULL || memcmp(&self->box, &box, sizeof box);
  self->box = box;

  if (self->buffer == NULL) {
    self->texture = NULL;  // it was the app's
    const struct wlr_drm_format *format = wlr_drm_format_set_get(
        zn_wlr_egl_get_dmabuf_render_formats(
            wlr_glew_renderer_get_egl(server->renderer)),
        DRM_FORMAT_ARGB8888);
    if (format == NULL) return false;
    self->buffer =
        wlr_allocator_create_buffer(server->allocator, width, height, format);
    if (self->buffer == NULL) return false;
  }

  pixman_region32_t damage;
  if (whole) {
    pixman_region32_init_rect(&damage, 0, 0, width, height);
  } else {
    pixman_region32_init(&damage);
    pixman_region32_copy(&damage, &self->dirty);
    pixman_region32_translate(&damage, -box.x, -box.y);
    wlr_region_scale(&damage, &damage, scale);
    if (scale != 1) wlr_region_expand(&damage, &damage, 1);
    pixman_region32_intersect_rect(&damage, &damage, 0, 0, width, height);
  }

  if (pixman_region32_not_empty(&damage)) {
    // the texture is made anew for what is drawn now to be seen in it
    if (self->texture) wlr_texture_destroy(self->texture);
    self->texture = NULL;
    if (wlr_renderer_begin_with_buffer(server->renderer, self->buffer)) {
      struct zn_picture_drawing drawing = {
          server->renderer, &self->box, scale, &damage};
      int count;
      pixman_box32_t *rects = pixman_region32_rectangles(&damage, &count);
      for (int i = 0; i < count; i++) {
        zn_picture_drawing_scissor(&drawing, &rects[i]);
        wlr_renderer_clear(server->renderer, (float[4]){0, 0, 0, 0});
      }
      wlr_surface_for_each_surface(surface, zn_picture_draw_surface, &drawing);
      wlr_renderer_scissor(server->renderer, NULL);
      wlr_renderer_end(server->renderer);
      self->texture = wlr_texture_from_buffer(server->renderer, self->buffer);
    }
    zn_picture_add_region(&self->damage, &damage);
  }
  pixman_region32_fini(&damage);
  return self->texture != NULL;
}

struct wlr_texture *
zn_picture_update(struct zn_picture *self)
{
  struct wlr_texture *own = wlr_surface_get_texture(self->surface);

  if (own == NULL || zn_picture_is_plain(self, own) ||
      !zn_picture_compose(self)) {
    if (own && self->buffer) {  // it was drawn together: another image
      pixman_region32_union_rect(
          &self->own_dirty, &self->own_dirty, 0, 0, own->width, own->height);
    }
    zn_picture_release_buffer(self);
    self->texture = own;
    self->box = (struct wlr_box){0, 0, self->surface->current.width,
        self->surface->current.height};
    if (own) zn_picture_add_region(&self->damage, &self->own_dirty);
  }
  pixman_region32_clear(&self->dirty);
  pixman_region32_clear(&self->own_dirty);
  return self->texture;
}

struct zn_picture *
zn_picture_create(struct wlr_surface *surface,
    void (*changed)(void *user_data, pixman_region32_t *region),
    void *user_data)
{
  struct zn_picture *self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    return NULL;
  }
  self->surface = surface;
  self->max_scale = 1;
  self->changed = changed;
  self->user_data = user_data;
  pixman_region32_init(&self->damage);
  pixman_region32_init(&self->dirty);
  pixman_region32_init(&self->own_dirty);
  pixman_region32_init(&self->news);
  wl_list_init(&self->part_list);
  zn_picture_add_part(self, NULL);
  return self;
}

void
zn_picture_set_scale(struct zn_picture *self, float scale)
{
  struct zn_picture_part *part;
  self->max_scale = scale;
  wl_list_for_each (part, &self->part_list, link) {
    zn_fractional_scale_send(
        part->subsurface ? part->subsurface->surface : self->surface,
        fmaxf(scale, 1));
  }
}

void
zn_picture_destroy(struct zn_picture *self)
{
  struct zn_picture_part *part, *tmp;
  wl_list_for_each_safe (part, tmp, &self->part_list, link) {
    zn_picture_part_destroy(part);
  }
  if (self->idle) wl_event_source_remove(self->idle);
  zn_picture_release_buffer(self);
  pixman_region32_fini(&self->damage);
  pixman_region32_fini(&self->dirty);
  pixman_region32_fini(&self->own_dirty);
  pixman_region32_fini(&self->news);
  free(self);
}
