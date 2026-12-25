#pragma once

#include <wlr/render/wlr_renderer.h>

struct zn_wlr_egl;

struct wlr_renderer *wlr_glew_renderer_create_with_drm_fd(int drm_fd);
struct wlr_renderer *wlr_glew_renderer_create(struct zn_wlr_egl *egl);

struct zn_wlr_egl *wlr_glew_renderer_get_egl(struct wlr_renderer *renderer);

struct wlr_glew_texture_attribs {
  uint32_t target;
  uint32_t tex;

  bool has_alpha;
};

bool wlr_texture_is_glew(struct wlr_texture *texture);

void wlr_glew_texture_get_attribs(
    struct wlr_texture *texture, struct wlr_glew_texture_attribs *attribs);

/**
 * Reads a part of the texture into `rgba`: rows of `width` pixels, the top one
 * first, with an alpha of 0xff if it has none. Not for images that can only be
 * drawn (target GL_TEXTURE_EXTERNAL_OES): returns false.
 */
bool wlr_glew_texture_read(struct wlr_texture *texture, int32_t x, int32_t y,
    int32_t width, int32_t height, uint8_t *rgba);
