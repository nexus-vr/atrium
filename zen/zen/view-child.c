#include "zen/view-child.h"

#include <cglm/affine.h>
#include <cglm/vec2.h>
#include <zen-common.h>

#include "zen/appearance/view-child.h"
#include "zen/board.h"
#include "zen/compose.h"
#include "zen/screen.h"
#include "zen/server.h"
#include "zen/view.h"

static void
zn_view_child_commit_appearance(struct zn_view_child *self)
{
  if (self->appearance_damage != 0) {
    zna_view_child_commit(self->_appearance, self->appearance_damage);
    self->appearance_damage = 0;
  }
}

static void
zn_view_child_get_surface_fbox(
    struct zn_view_child *self, struct wlr_fbox *fbox)
{
  struct wlr_fbox surface_fbox;
  if (self->view == NULL) {
    *fbox = (struct wlr_fbox){0};
    return;
  }
  zn_view_get_surface_fbox(self->view, &surface_fbox);

  double sx, sy;
  self->impl->get_toplevel_coords(self, 0, 0, &sx, &sy);

  fbox->x = surface_fbox.x + sx;
  fbox->y = surface_fbox.y + sy;
  fbox->width = self->surface->current.width;
  fbox->height = self->surface->current.height;
}

static void
zn_view_child_update_geometry(struct zn_view_child *self)
{
  if (self->view == NULL) {  // its window is gone: nothing to show
    glm_mat4_identity(self->geometry.transform);
    glm_vec2_zero(self->geometry.size);
  } else if (self->view->floating.placed) {
    struct wlr_fbox child_fbox, view_fbox;
    zn_view_child_get_surface_fbox(self, &child_fbox);
    zn_view_get_surface_fbox(self->view, &view_fbox);
    float ppm = self->view->floating.pixel_per_meter;

    self->geometry.size[0] = child_fbox.width / ppm;
    self->geometry.size[1] = child_fbox.height / ppm;

    // in front of the window, offset from its top-left corner
    glm_mat4_copy(self->view->geometry.transform, self->geometry.transform);
    glm_translate(self->geometry.transform,
        (vec3){(child_fbox.x - view_fbox.x) / ppm,
            -(child_fbox.y - view_fbox.y) / ppm, 0.002f});  // 2 mm above

    // bend with the window
    self->geometry.curve_center = self->view->geometry.size[0] / 2.f -
                                  (float)(child_fbox.x - view_fbox.x) / ppm;
    self->geometry.curve_radius = zn_view_get_curve_radius(self->view);
  } else if (self->view->board) {
    struct wlr_fbox view_fbox, board_local_view_geom;

    zn_view_child_get_surface_fbox(self, &view_fbox);
    zn_board_box_effective_to_local_geom(
        self->view->board, &view_fbox, &board_local_view_geom);

    self->geometry.size[0] = board_local_view_geom.width;
    self->geometry.size[1] = board_local_view_geom.height;

    self->geometry.curve_radius = 0;
    glm_mat4_copy(
        self->view->board->geometry.transform, self->geometry.transform);
    // TODO: better z-index calculating
    glm_translate(self->geometry.transform,
        (vec3){board_local_view_geom.x, board_local_view_geom.y,
            VIEW_MIN_Z_OFFSET_ON_BOARD +
                VIEW_Z_OFFSET_GAP * (self->view->z_index + 1)});
  } else {
    glm_mat4_identity(self->geometry.transform);
    glm_vec2_zero(self->geometry.size);
  }

  self->appearance_damage |= ZNA_VIEW_DAMAGE_GEOMETRY;
}

static void
zn_view_child_add_damage_fbox(
    struct zn_view_child *self, struct wlr_fbox *effective_box)
{
  if (self->view == NULL) return;
  struct zn_board *board = self->view->board;
  struct zn_screen *screen = board ? board->screen : NULL;

  if (screen != NULL) {
    zn_screen_damage(screen, effective_box);
  }
}

/** @param region in surface pixels */
static void
zn_view_child_add_damage_region(
    struct zn_view_child *self, pixman_region32_t *region)
{
  struct wlr_fbox surface_box;
  zn_view_child_get_surface_fbox(self, &surface_box);

  int count;
  pixman_box32_t *rects = pixman_region32_rectangles(region, &count);
  for (int i = 0; i < count; ++i) {
    struct wlr_fbox box = {surface_box.x + rects[i].x1,
        surface_box.y + rects[i].y1, rects[i].x2 - rects[i].x1,
        rects[i].y2 - rects[i].y1};
    zn_view_child_add_damage_fbox(self, &box);
  }
}

static void
zn_view_child_damage_whole(struct zn_view_child *self)
{
  struct wlr_box box;
  wlr_surface_get_extends(self->surface, &box);

  pixman_region32_t region;
  pixman_region32_init_rect(&region, box.x, box.y, box.width, box.height);
  zn_view_child_add_damage_region(self, &region);
  pixman_region32_fini(&region);
}

/** Something over, under or beside the popup's own surface has changed. */
static void
zn_view_child_handle_picture_changed(void *user_data, pixman_region32_t *region)
{
  struct zn_view_child *self = user_data;
  zn_view_child_add_damage_region(self, region);
  self->appearance_damage |=
      ZNA_VIEW_CHILD_DAMAGE_TEXTURE | ZNA_VIEW_CHILD_DAMAGE_GEOMETRY;
  zn_view_child_commit_appearance(self);
}

static void
zn_view_child_handle_view_destroy(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_view_child *self =
      zn_container_of(listener, self, view_destroy_listener);
  self->view = NULL;
  wl_list_remove(&self->view_destroy_listener.link);
  wl_list_init(&self->view_destroy_listener.link);
  zn_view_child_update_geometry(self);
  zn_view_child_commit_appearance(self);
}

static void
zn_view_child_handle_commit(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_view_child *self = zn_container_of(listener, self, commit_listener);
  pixman_region32_t damage;

  // as near as its window
  if (self->view)
    zn_picture_set_scale(self->picture, self->view->picture->max_scale);

  pixman_region32_init(&damage);

  wlr_surface_get_effective_damage(self->surface, &damage);
  zn_view_child_add_damage_region(self, &damage);

  if (pixman_region32_not_empty(&damage)) {
    self->appearance_damage |= ZNA_VIEW_DAMAGE_TEXTURE;
  }

  pixman_region32_fini(&damage);

  // FIXME: Update geometry more efficiently
  zn_view_child_update_geometry(self);

  zn_view_child_commit_appearance(self);
}

struct zn_view_child *
zn_view_child_create(struct wlr_surface *surface, struct zn_view *view,
    const struct zn_view_child_interface *impl, void *user_data)
{
  struct zn_view_child *self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    goto err;
  }

  self->user_data = user_data;
  self->surface = surface;
  self->impl = impl;
  self->view = view;
  self->view_destroy_listener.notify = zn_view_child_handle_view_destroy;
  if (view) {
    wl_signal_add(&view->events.destroy, &self->view_destroy_listener);
  } else {
    wl_list_init(&self->view_destroy_listener.link);
  }

  // before anything that shows it, and before the commit listener below: the
  // picture hears of a commit first
  self->picture =
      zn_picture_create(surface, zn_view_child_handle_picture_changed, self);
  if (self->picture == NULL) goto err_free;

  struct zn_server *server = zn_server_get_singleton();
  self->_appearance = zna_view_child_create(self, server->appearance_system);
  if (self->_appearance == NULL) {
    zn_error("Failed to create a zna_view_child");
    goto err_picture;
  }

  glm_vec2_zero(self->geometry.size);
  glm_mat4_identity(self->geometry.transform);

  self->commit_listener.notify = zn_view_child_handle_commit;
  wl_signal_add(&surface->events.commit, &self->commit_listener);

  return self;

err_picture:
  zn_picture_destroy(self->picture);

err_free:
  wl_list_remove(&self->view_destroy_listener.link);
  free(self);

err:
  return NULL;
}

void
zn_view_child_destroy(struct zn_view_child *self)
{
  zn_view_child_damage_whole(self);
  wl_list_remove(&self->commit_listener.link);
  wl_list_remove(&self->view_destroy_listener.link);
  zna_view_child_destroy(self->_appearance);
  zn_picture_destroy(self->picture);
  free(self);
}
