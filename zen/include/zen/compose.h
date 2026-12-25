#pragma once

#include <pixman.h>
#include <stdbool.h>
#include <wayland-server-core.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_surface.h>

/**
 * The whole picture of a window or a popup. Most are one surface, whose image
 * is used as it is. Apps can also lay more surfaces over and under it (a
 * video, a web page, a title bar), or show their image cropped, scaled or
 * turned. Those are drawn together here into one image, so the headset,
 * "capture" and screen sharing all get what the app means to show.
 */
struct zn_picture {
  struct wlr_surface *surface;  // nonnull; the window's or popup's own

  // The sharpest it is worth drawing, in image pixels per surface pixel
  // (zn_picture_set_scale)
  float max_scale;

  // As of the last zn_picture_update():
  struct wlr_texture *texture;  // nullable; only until the app's next commit
  struct wlr_box box;  // what it shows, from the surface's top-left corner, in
                       // surface pixels: more than the surface if anything
                       // sticks out of it

  uint32_t serial;           // another number whenever the app changed it
  pixman_region32_t damage;  // what the headset doesn't have yet, in image
                             // pixels (zna clears it)

  // Be private: what the app has changed ...
  pixman_region32_t dirty;      // since the last update, in surface pixels
  pixman_region32_t own_dirty;  // of the surface's own image, in its pixels
  pixman_region32_t news;       // around the surface, since `changed`

  struct wl_list part_list;      // zn_picture_part.link
  struct wlr_buffer *buffer;     // nullable: only when drawn together
  struct wl_event_source *idle;  // nullable

  void (*changed)(void *user_data, pixman_region32_t *region);
  void *user_data;
};

/**
 * Brings the picture up to date. It costs nothing if nothing changed. Not
 * while something else is being drawn (wlr_renderer_begin).
 * @return nullable: there is nothing to see yet
 */
struct wlr_texture *zn_picture_update(struct zn_picture *self);

/**
 * @param changed something around the surface has changed; region says where,
 * in surface pixels. The surface's own commits are the caller's to notice,
 * and by then the picture knows about them.
 */
struct zn_picture *zn_picture_create(struct wlr_surface *surface,
    void (*changed)(void *user_data, pixman_region32_t *region),
    void *user_data);

/**
 * How sharp the picture is worth drawing, in image pixels per surface pixel.
 * The app is asked for as many; what is finer than that is drawn coarser.
 */
void zn_picture_set_scale(struct zn_picture *self, float scale);

void zn_picture_destroy(struct zn_picture *self);

/**
 * Draws one surface's image, cropped, scaled and turned as the app asked,
 * over `box` of what is being drawn, but only within `damage`.
 * @param scissor sets the scissor to a rectangle of `damage`
 */
void zn_compose_surface(struct wlr_renderer *renderer,
    struct wlr_surface *surface, const struct wlr_box *box,
    const float projection[static 9], pixman_region32_t *damage,
    void (*scissor)(void *user_data, pixman_box32_t *rect), void *user_data);
