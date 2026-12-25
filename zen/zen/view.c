#include "zen/view.h"

#include <math.h>

#include <cairo.h>

#include <cglm/affine.h>
#include <cglm/mat4.h>
#include <cglm/quat.h>
#include <cglm/vec2.h>
#include <cglm/vec3.h>
#include <time.h>
#include <wlr/util/edges.h>
#include <zen-common.h>

#include "zen/board.h"
#include "zen/compose.h"
#include "zen/screen.h"
#include "zen/server.h"
#include "zen/wlr/render/glew.h"
#include "zen/xr-input.h"

static void
zn_view_update_floating_geometry(struct zn_view *self)
{
  struct wlr_fbox surface_fbox;
  zn_view_get_surface_fbox(self, &surface_fbox);

  float ppm = self->floating.pixel_per_meter;
  vec2 size = {surface_fbox.width / ppm, surface_fbox.height / ppm};

  // Keep the top-left corner where it is when the window is resized, so a
  // window grows to the right and down like on a desktop.
  if (self->floating.size[0] > 0 && self->floating.size[1] > 0 &&
      (size[0] != self->floating.size[0] ||
          size[1] != self->floating.size[1])) {
    vec3 shift = {(size[0] - self->floating.size[0]) / 2.f,
        -(size[1] - self->floating.size[1]) / 2.f, 0};
    glm_quat_rotatev(self->floating.rotation, shift, shift);
    glm_vec3_add(self->floating.center, shift, self->floating.center);
  }
  glm_vec2_copy(size, self->floating.size);

  glm_vec2_copy(size, self->geometry.size);

  // geometry.transform's origin is the surface's top-left corner
  glm_mat4_identity(self->geometry.transform);
  glm_translate(self->geometry.transform, self->floating.center);
  glm_quat_rotate(
      self->geometry.transform, self->floating.rotation, self->geometry.transform);
  glm_translate(self->geometry.transform, (vec3){-size[0] / 2.f, size[1] / 2.f, 0});
}

static void
zn_view_update_geometry(struct zn_view *self)
{
  if (self->floating.placed) {
    zn_view_update_floating_geometry(self);
  } else if (self->board) {
    struct wlr_fbox view_fbox, board_local_view_geom;

    // FIXME: take window geometry into account
    zn_view_get_surface_fbox(self, &view_fbox);
    zn_board_box_effective_to_local_geom(
        self->board, &view_fbox, &board_local_view_geom);

    self->geometry.size[0] = board_local_view_geom.width;
    self->geometry.size[1] = board_local_view_geom.height;

    glm_mat4_copy(self->board->geometry.transform, self->geometry.transform);
    glm_translate(self->geometry.transform,
        (vec3){board_local_view_geom.x, board_local_view_geom.y,
            VIEW_MIN_Z_OFFSET_ON_BOARD + VIEW_Z_OFFSET_GAP * self->z_index});
  } else {
    glm_mat4_identity(self->geometry.transform);
    glm_vec2_zero(self->geometry.size);
  }

  self->appearance_damage |= ZNA_VIEW_DAMAGE_GEOMETRY;
}

void
zn_view_update_z_index(struct zn_view *self, uint32_t z_index)
{
  if (self->z_index == z_index) {
    return;
  }
  self->z_index = z_index;
  zn_view_update_geometry(self);
}

static void
zn_view_handle_board_destroy(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_view *self =
      zn_container_of(listener, self, board_destroy_listener);
  zn_view_move(self, NULL, 0, 0);

  zn_view_commit_appearance(self);
}

static void
zn_view_add_damage_fbox(struct zn_view *self, struct wlr_fbox *effective_box)
{
  struct zn_board *board = self->board;
  struct zn_screen *screen = board ? board->screen : NULL;

  if (screen != NULL) {
    zn_screen_damage(screen, effective_box);
  }
}

/** @param region in surface pixels */
static void
zn_view_add_damage_region(struct zn_view *self, pixman_region32_t *region)
{
  struct wlr_fbox surface_box;
  zn_view_get_surface_fbox(self, &surface_box);

  int count;
  pixman_box32_t *rects = pixman_region32_rectangles(region, &count);
  for (int i = 0; i < count; ++i) {
    struct wlr_fbox box = {surface_box.x + rects[i].x1,
        surface_box.y + rects[i].y1, rects[i].x2 - rects[i].x1,
        rects[i].y2 - rects[i].y1};
    zn_view_add_damage_fbox(self, &box);
  }
}

/** Something over, under or beside the window's own surface has changed. */
static void
zn_view_handle_picture_changed(void *user_data, pixman_region32_t *region)
{
  struct zn_view *self = user_data;
  zn_view_add_damage_region(self, region);
  self->appearance_damage |=
      ZNA_VIEW_DAMAGE_TEXTURE | ZNA_VIEW_DAMAGE_GEOMETRY;
  zn_view_commit_appearance(self);
}

static void
zn_view_handle_commit(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_view *self = zn_container_of(listener, self, commit_listener);
  struct wlr_fbox damage_box, surface_box;
  pixman_region32_t damage;

  zn_view_get_surface_fbox(self, &surface_box);

  pixman_region32_init(&damage);

  wlr_surface_get_effective_damage(self->surface, &damage);

  struct wlr_box window_geom;
  self->impl->get_window_geom(self, &window_geom);

  // geometry was changed
  if (self->prev_surface_fbox.x != -window_geom.x ||
      self->prev_surface_fbox.y != -window_geom.y) {
    damage_box = self->prev_surface_fbox;
    damage_box.x += self->x;
    damage_box.y += self->y;
    zn_view_add_damage_fbox(self, &damage_box);

    // add damage with *updated* surface box
    zn_view_get_surface_fbox(self, &damage_box);
    zn_view_add_damage_fbox(self, &damage_box);
  } else {
    zn_view_add_damage_region(self, &damage);
  }

  if (pixman_region32_not_empty(&damage)) {
    self->appearance_damage |= ZNA_VIEW_DAMAGE_TEXTURE;
  }

  pixman_region32_fini(&damage);

  const uint32_t last_serial = self->impl->get_current_configure_serial(self);

  if (self->fullscreen.serial != 0 && self->fullscreen.serial == last_serial) {
    // the app took its theatre (or old) size: settle centred on the spot.
    // (X apps report the configure done at once and resize a little later,
    // so keep re-centring until the size arrives, or a few commits pass.)
    zn_view_set_floating_pose(self, self->fullscreen.center,
        self->fullscreen.rotation, self->fullscreen.pixel_per_meter);
    self->appearance_damage |= ZNA_VIEW_DAMAGE_GEOMETRY;
    struct wlr_fbox now;
    zn_view_get_view_fbox(self, &now);
    if ((fabs(now.width - self->fullscreen.width) < 1 &&
            fabs(now.height - self->fullscreen.height) < 1) ||
        ++self->fullscreen.settle_commits > 30) {
      self->fullscreen.serial = 0;
    }
  }

  if (self->maximize_status.changed_serial == last_serial) {
    self->maximize_status.changed_serial = 0;
    if (self->maximize_status.maximized) {
      zn_view_move(self, self->board, 0, 0);
    } else {
      zn_view_move(self, self->board, self->maximize_status.reset_box.x,
          self->maximize_status.reset_box.y);
    }
  }

  if (self->resize_status.resizing &&
      self->resize_status.edges & (WLR_EDGE_LEFT | WLR_EDGE_TOP)) {
    struct wlr_surface *surface = data;
    int dx = 0, dy = 0;
    if (self->resize_status.edges & WLR_EDGE_LEFT) {
      dx = surface->previous.width - surface->current.width;
    }
    if (self->resize_status.edges & WLR_EDGE_TOP) {
      dy = surface->previous.height - surface->current.height;
    }
    zn_view_move(self, self->board, self->x + dx, self->y + dy);

    if (self->resize_status.last_serial == last_serial) {
      self->resize_status.resizing = false;
    }
  }

  self->prev_surface_fbox.x = -window_geom.x;
  self->prev_surface_fbox.y = -window_geom.y;
  self->prev_surface_fbox.width = surface_box.width;
  self->prev_surface_fbox.height = surface_box.height;

  // FIXME: Update geometry more efficiently
  zn_view_update_geometry(self);

  zn_view_commit_appearance(self);
}

static void
zn_view_damage_whole(struct zn_view *self)
{
  struct wlr_fbox fbox;
  struct wlr_box box;

  zn_view_get_surface_fbox(self, &fbox);
  wlr_surface_get_extends(self->surface, &box);
  fbox.x += box.x;
  fbox.y += box.y;
  fbox.width = box.width;
  fbox.height = box.height;

  zn_view_add_damage_fbox(self, &fbox);
}

// The headset draws about 90 frames a second; sending a window's changes
// more often than that (the controller moves it up to 250 times a second)
// only queued messages up and made it trail behind the hand.
#define APPEARANCE_INTERVAL_MSEC 11

static int64_t
zn_view_now_msec(void)
{
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

// ... and this long after, a picture that had to wait is tried again
#define RETRY_INTERVAL_MSEC 4

static void
zn_view_send_appearance(struct zn_view *self)
{
  uint32_t damage = self->appearance_damage;
  if (damage == 0) return;
  self->appearance_damage = zna_view_commit(self->_appearance, damage);
  if (self->appearance_damage != damage)
    self->last_appearance_commit_msec = zn_view_now_msec();
  if (self->appearance_damage != 0 && self->appearance_timer &&
      !zn_view_is_absent(self)) {
    wl_event_source_timer_update(self->appearance_timer, RETRY_INTERVAL_MSEC);
  }
}

static int
zn_view_handle_appearance_timer(void *data)
{
  zn_view_send_appearance(data);
  return 0;
}

void
zn_view_commit_appearance(struct zn_view *self)
{
  if (self->appearance_damage == 0) return;

  int64_t since = zn_view_now_msec() - self->last_appearance_commit_msec;
  if (since >= APPEARANCE_INTERVAL_MSEC || self->appearance_timer == NULL) {
    zn_view_send_appearance(self);
  } else {
    // the rest goes with the next frame: re-arming always aims at the same
    // moment, the interval after the last update
    wl_event_source_timer_update(
        self->appearance_timer, (int)(APPEARANCE_INTERVAL_MSEC - since));
  }
}

// What the headset can show of a picture: so many pixels in each degree of
// what you see. A Quest 2 has 20; a little more makes text crisper.
#define SHARPEST_PIXELS_PER_DEGREE 22.f
#define SHARPNESS_FRAMES 30  // looked at every so many frames

float
zn_view_get_pixels_per_degree(struct zn_view *self)
{
  vec3 head;
  versor rotation;
  if (!self->floating.placed ||
      !zn_xr_input_get_head_pose(
          zn_server_get_singleton()->xr_input, head, rotation))
    return 0;
  return self->floating.pixel_per_meter *
         glm_vec3_distance(head, self->floating.center) * GLM_PIf / 180;
}

/**
 * Asks the app for more pixels while its window is near you, large, or under
 * the lens. A film that is too much for the cable is sent coarser instead of as
 * single pictures.
 */
static void
zn_view_update_sharpness(struct zn_view *self)
{
  float room = zna_view_take_room(self->_appearance);
  float pixels = zn_view_get_pixels_per_degree(self);
  if (pixels == 0 || zn_view_is_absent(self)) return;

  float now = self->picture->max_scale;
  float wanted = SHARPEST_PIXELS_PER_DEGREE / pixels *
                 zna_view_get_lens(self->_appearance);
  wanted = glm_clamp(wanted, 1, 2);
  wanted = fmaxf(fminf(wanted, now * sqrtf(room)), .5f);

  // in steps, and not while it is on its way: each makes the app draw all anew
  float next = fabsf(wanted - now) > .2f ? roundf(wanted * 4) / 4 : now;
  if (next != self->next_scale) {
    self->next_scale = next;
    return;
  }

  zn_picture_set_scale(self->picture, next);  // even if only a part is new
  if (next == now) return;
  self->appearance_damage |= ZNA_VIEW_DAMAGE_TEXTURE | ZNA_VIEW_DAMAGE_GEOMETRY;
  zn_view_commit_appearance(self);
}

// Apps whose window isn't shown draw once in so many frames
#define ABSENT_FRAMES 15

bool
zn_view_handle_frame(struct zn_view *self)
{
  if (++self->frames % SHARPNESS_FRAMES == 0) zn_view_update_sharpness(self);
  if (zn_view_is_absent(self))
    return self->viewers > 0 || self->frames % ABSENT_FRAMES == 0;
  return !(self->appearance_damage & ZNA_VIEW_DAMAGE_TEXTURE);
}

void
zn_view_get_surface_fbox(struct zn_view *self, struct wlr_fbox *fbox)
{
  struct wlr_box window_geom;
  self->impl->get_window_geom(self, &window_geom);

  fbox->x = self->x - window_geom.x;
  fbox->y = self->y - window_geom.y;
  fbox->width = self->surface->current.width;
  fbox->height = self->surface->current.height;
}

void
zn_view_get_view_fbox(struct zn_view *self, struct wlr_fbox *fbox)
{
  struct wlr_box window_geom;
  self->impl->get_window_geom(self, &window_geom);

  fbox->x = self->x;
  fbox->y = self->y;
  fbox->width = window_geom.width;
  fbox->height = window_geom.height;
}

void
zn_view_bring_to_front(struct zn_view *self)
{
  if (!self->board) {
    return;
  }

  wl_list_remove(&self->board_link);
  wl_list_insert(self->board->view_list.prev, &self->board_link);
  zn_board_rearrange_view(self->board);

  zn_view_damage_whole(self);
}

void
zn_view_move(struct zn_view *self, struct zn_board *board, double x, double y)
{
  if (self->board != board) {
    if (self->board) {
      wl_list_remove(&self->board_destroy_listener.link);
      wl_list_init(&self->board_destroy_listener.link);
      wl_list_remove(&self->board_link);
      wl_list_init(&self->board_link);
    }

    if (board) {
      wl_signal_add(&board->events.destroy, &self->board_destroy_listener);
      wl_list_insert(&board->view_list, &self->board_link);
    }
  }

  zn_view_damage_whole(self);

  self->x = x;
  self->y = y;

  self->board = board;

  zn_view_damage_whole(self);

  zn_view_update_geometry(self);
}

// A new window fades in and grows from 94% over this long (ease-out).
#define APPEAR_MSEC 260

static int
zn_view_handle_appear_timer(void *data)
{
  struct zn_view *self = data;
  float t = (float)(zn_view_now_msec() - self->floating.appear_start_msec) /
            APPEAR_MSEC;
  if (t >= 1.f) {
    self->floating.appear = 1.f;
  } else {
    float left = 1.f - (t < 0.f ? 0.f : t);
    self->floating.appear = 1.f - left * left * left;
    wl_event_source_timer_update(self->appear_timer, APPEARANCE_INTERVAL_MSEC);
  }
  self->appearance_damage |= ZNA_VIEW_DAMAGE_GEOMETRY;
  zn_view_commit_appearance(self);
  return 0;
}

void
zn_view_play_appear(struct zn_view *self)
{
  if (!self->floating.placed || self->appear_timer == NULL) return;
  self->floating.appear = 0.f;
  self->floating.appear_start_msec = zn_view_now_msec();
  wl_event_source_timer_update(self->appear_timer, APPEARANCE_INTERVAL_MSEC);
}

// The ring where an AI clicked grows and fades over this long.
#define MARK_MSEC 550
#define FLASH_MSEC 300

static int
zn_view_handle_mark_timer(void *data)
{
  struct zn_view *self = data;
  int64_t now = zn_view_now_msec();
  float mark = (float)(now - self->floating.mark_start_msec) / MARK_MSEC;
  float flash = (float)(now - self->floating.flash_start_msec) / FLASH_MSEC;
  self->floating.mark_progress = mark < 1.f ? fmaxf(mark, 0.f) : -1.f;
  self->floating.flash = 1.f - glm_clamp(flash, 0.f, 1.f);
  if (mark < 1.f || flash < 1.f)
    wl_event_source_timer_update(self->mark_timer, APPEARANCE_INTERVAL_MSEC);
  self->appearance_damage |= ZNA_VIEW_DAMAGE_GEOMETRY;
  zn_view_commit_appearance(self);
  return 0;
}

void
zn_view_flash(struct zn_view *self)
{
  if (self->mark_timer == NULL) return;
  self->floating.flash_start_msec = zn_view_now_msec();
  wl_event_source_timer_update(self->mark_timer, 1);
}

void
zn_view_mark(struct zn_view *self, float x, float y)
{
  if (self->mark_timer == NULL) return;
  self->floating.mark[0] = x;
  self->floating.mark[1] = y;
  self->floating.mark_progress = 0.f;
  self->floating.mark_start_msec = zn_view_now_msec();
  wl_event_source_timer_update(self->mark_timer, 1);
}

float
zn_view_get_curve_radius(struct zn_view *self)
{
  if (!self->floating.placed) return 0.f;
  if (self->floating.bend_radius > 0) return self->floating.bend_radius;
  return self->floating.chromeless ? 0.f : ZN_VIEW_CURVE_RADIUS;
}

void
zn_view_set_floating_pose(
    struct zn_view *self, vec3 center, versor rotation, float pixel_per_meter)
{
  if (!self->floating.placed && self->appear_timer) {
    // first time in the world: fade in
    self->floating.appear = 0.f;
    self->floating.appear_start_msec = zn_view_now_msec();
    wl_event_source_timer_update(self->appear_timer, APPEARANCE_INTERVAL_MSEC);
  }
  self->floating.placed = true;
  glm_vec3_copy(center, self->floating.center);
  glm_quat_copy(rotation, self->floating.rotation);
  self->floating.pixel_per_meter = pixel_per_meter;
  glm_vec2_zero(self->floating.size);  // do not shift the new center

  zn_view_update_geometry(self);
}

void
zn_view_set_maximized(struct zn_view *self, bool maximized)
{
  if (!self->board || self->maximize_status.maximized == maximized) {
    self->impl->schedule_configure(self);
    return;
  }

  double width, height;
  if (maximized) {
    zn_view_get_view_fbox(self, &self->maximize_status.reset_box);
    zn_board_get_effective_size(self->board, &width, &height);
  } else {
    width = self->maximize_status.reset_box.width;
    height = self->maximize_status.reset_box.height;
  }

  self->impl->set_maximized(self, maximized);
  self->maximize_status.changed_serial =
      self->impl->set_size(self, width, height);
  self->maximize_status.maximized = maximized;
}

void
zn_view_set_fullscreen(struct zn_view *self, bool fullscreen, vec3 center,
    versor rotation, float pixel_per_meter, float bend_radius, double width,
    double height)
{
  if (!self->floating.placed) return;

  if (fullscreen) {
    if (!self->fullscreen.active) {
      zn_view_get_view_fbox(self, &self->fullscreen.reset_box);
      glm_vec3_copy(self->floating.center, self->fullscreen.reset_center);
      glm_quat_copy(self->floating.rotation, self->fullscreen.reset_rotation);
      self->fullscreen.reset_pixel_per_meter = self->floating.pixel_per_meter;
      self->fullscreen.reset_bend_radius = self->floating.bend_radius;
    }
    glm_vec3_copy(center, self->fullscreen.center);
    glm_quat_copy(rotation, self->fullscreen.rotation);
    self->fullscreen.pixel_per_meter = pixel_per_meter;
    self->fullscreen.bend_radius = bend_radius;
  } else {
    if (!self->fullscreen.active) {
      if (self->impl->set_fullscreen) self->impl->set_fullscreen(self, false);
      return;
    }
    glm_vec3_copy(self->fullscreen.reset_center, self->fullscreen.center);
    glm_quat_copy(self->fullscreen.reset_rotation, self->fullscreen.rotation);
    self->fullscreen.pixel_per_meter = self->fullscreen.reset_pixel_per_meter;
    self->fullscreen.bend_radius = self->fullscreen.reset_bend_radius;
    width = self->fullscreen.reset_box.width;
    height = self->fullscreen.reset_box.height;
  }
  self->fullscreen.active = fullscreen;

  if (self->impl->set_fullscreen) self->impl->set_fullscreen(self, fullscreen);
  self->fullscreen.width = width;
  self->fullscreen.height = height;
  self->fullscreen.settle_commits = 0;
  self->fullscreen.serial = self->impl->set_size(self, width, height);
  self->floating.bend_radius = self->fullscreen.bend_radius;

  // move now (an app slow to resize still gets its screen), and again
  // centred when the new size arrives (the commit handler above)
  zn_view_set_floating_pose(self, self->fullscreen.center,
      self->fullscreen.rotation, self->fullscreen.pixel_per_meter);
  zn_view_commit_appearance(self);
}

struct zn_view *
zn_view_create(struct wlr_surface *surface,
    const struct zn_view_interface *impl, void *user_data)
{
  struct zn_view *self;
  struct zn_server *server = zn_server_get_singleton();

  self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    goto err;
  }

  self->surface = surface;
  self->impl = impl;
  self->user_data = user_data;

  // before anything that shows it, and before the commit listener below: the
  // picture hears of a commit first
  self->picture =
      zn_picture_create(surface, zn_view_handle_picture_changed, self);
  if (self->picture == NULL) goto err_free;

  self->_appearance = zna_view_create(self, server->appearance_system);
  if (self->_appearance == NULL) {
    zn_error("Failed to create a zna_view");
    goto err_picture;
  }

  wl_list_init(&self->link);
  wl_list_init(&self->board_link);

  glm_vec2_zero(self->geometry.size);
  glm_mat4_identity(self->geometry.transform);

  wl_signal_init(&self->events.destroy);
  wl_signal_init(&self->events.floating_move_request);
  wl_signal_init(&self->events.fullscreen_request);

  self->floating.placed = false;
  self->floating.appear = 1.f;
  self->floating.mark_progress = -1.f;
  glm_quat_identity(self->floating.rotation);

  self->board_destroy_listener.notify = zn_view_handle_board_destroy;
  wl_list_init(&self->board_destroy_listener.link);

  self->commit_listener.notify = zn_view_handle_commit;
  wl_signal_add(&surface->events.commit, &self->commit_listener);

  self->appearance_timer = wl_event_loop_add_timer(
      wl_display_get_event_loop(zn_server_get_singleton()->display),
      zn_view_handle_appearance_timer, self);
  self->appear_timer = wl_event_loop_add_timer(
      wl_display_get_event_loop(zn_server_get_singleton()->display),
      zn_view_handle_appear_timer, self);
  self->mark_timer = wl_event_loop_add_timer(
      wl_display_get_event_loop(zn_server_get_singleton()->display),
      zn_view_handle_mark_timer, self);

  return self;

err_picture:
  zn_picture_destroy(self->picture);

err_free:
  free(self);

err:
  return NULL;
}

void
zn_view_destroy(struct zn_view *self)
{
  zn_view_damage_whole(self);
  // mutable: closing its popups (focus moves away) removes their listeners
  wl_signal_emit_mutable(&self->events.destroy, NULL);

  wl_list_remove(&self->board_link);
  zn_board_rearrange_view(self->board);

  wl_list_remove(&self->link);
  wl_list_remove(&self->board_destroy_listener.link);
  wl_list_remove(&self->commit_listener.link);
  wl_list_remove(&self->events.destroy.listener_list);
  wl_list_remove(&self->events.floating_move_request.listener_list);
  if (self->appearance_timer) wl_event_source_remove(self->appearance_timer);
  if (self->appear_timer) wl_event_source_remove(self->appear_timer);
  if (self->mark_timer) wl_event_source_remove(self->mark_timer);
  zna_view_destroy(self->_appearance);
  zn_picture_destroy(self->picture);
  free(self);
}

bool
zn_view_get_content(
    struct zn_view *self, struct wlr_box *geometry, struct wlr_box *box)
{
  struct wlr_texture *texture = zn_picture_update(self->picture);
  if (texture == NULL || !wlr_texture_is_glew(texture)) return false;

  struct wlr_box *whole = &self->picture->box;
  self->impl->get_window_geom(self, geometry);
  if (wlr_box_empty(geometry)) *geometry = *whole;
  if (!wlr_box_intersection(geometry, geometry, whole)) return false;

  float x = (float)texture->width / whole->width;
  float y = (float)texture->height / whole->height;
  box->x = lroundf((geometry->x - whole->x) * x);
  box->y = lroundf((geometry->y - whole->y) * y);
  box->width =
      lroundf((geometry->x + geometry->width - whole->x) * x) - box->x;
  box->height =
      lroundf((geometry->y + geometry->height - whole->y) * y) - box->y;
  return !wlr_box_empty(box);
}

bool
zn_view_capture_png(struct zn_view *self, const char *path)
{
  struct wlr_box geometry, box;
  if (!zn_view_get_content(self, &geometry, &box)) return false;

  cairo_surface_t *image =
      cairo_image_surface_create(CAIRO_FORMAT_ARGB32, box.width, box.height);
  if (cairo_surface_status(image) != CAIRO_STATUS_SUCCESS ||
      !wlr_glew_texture_read(self->picture->texture, box.x, box.y, box.width,
          box.height, cairo_image_surface_get_data(image))) {
    cairo_surface_destroy(image);
    return false;
  }

  // GL RGBA bytes (premultiplied) -> cairo ARGB32 words
  uint8_t *in = cairo_image_surface_get_data(image);
  uint32_t *out = (uint32_t *)in;
  for (int i = 0; i < box.width * box.height; i++, in += 4) {
    out[i] = (uint32_t)in[3] << 24 | (uint32_t)in[0] << 16 |
             (uint32_t)in[1] << 8 | in[2];
  }
  cairo_surface_mark_dirty(image);

  if (box.width != geometry.width || box.height != geometry.height) {
    cairo_surface_t *scaled = cairo_image_surface_create(
        CAIRO_FORMAT_ARGB32, geometry.width, geometry.height);
    cairo_t *cr = cairo_create(scaled);
    cairo_scale(cr, (double)geometry.width / box.width,
        (double)geometry.height / box.height);
    cairo_set_source_surface(cr, image, 0, 0);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_destroy(image);
    image = scaled;
  }

  char tmp[4096];
  snprintf(tmp, sizeof tmp, "%s.tmp", path);
  bool ok = cairo_surface_write_to_png(image, tmp) == CAIRO_STATUS_SUCCESS &&
            rename(tmp, path) == 0;
  cairo_surface_destroy(image);
  return ok;
}
