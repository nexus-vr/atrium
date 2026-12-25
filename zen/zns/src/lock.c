#include "zns/lock.h"

#include <cairo.h>
#include <cglm/affine.h>
#include <cglm/quat.h>
#include <cglm/vec3.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wlr/types/wlr_keyboard.h>
#include <zen-common.h>

#include "zns/shell.h"
#include "zns/view.h"
#include "zen/appearance/frame.h"
#include "zen/appearance/view.h"
#include "zen/hook.h"
#include "zen/input/input-manager.h"
#include "zen/ray.h"
#include "zen/scene.h"
#include "zen/server.h"
#include "zen/view.h"
#include "zen/xr-input.h"

#define LOCK_DISTANCE 0.85f        // meters in front of the eyes
#define LOCK_DROP 0.06f            // a little below eye level
#define LOCK_PIXEL_PER_METER 1354  // as Zen's own panels
#define LOCK_FOLLOW_ANGLE 32.f     // degrees off to one side: comes back
#define LOCK_FOLLOW_MS 450
#define IDLE_CHECK_MS 10000
#define RESPAWN_MS 800
#define START_MS 6000  // the panel has that long to open: then another one is tried

// what is there without a panel: meters, and pixels to a meter
#define SIGN_AFTER_MS 2500
#define SIGN_WIDTH 0.44f
#define SIGN_HEIGHT 0.15f
#define SIGN_SCALE 2000
#define SIGN_DENSITY 0.96f

static void
zns_lock_state_path(char *path, size_t size)
{
  const char *runtime = getenv("XDG_RUNTIME_DIR");
  snprintf(path, size, "%s/zen-locked", runtime ? runtime : "/tmp");
}

bool
zns_lock_is_panel(struct zn_view *view)
{
  const char *app_id =
      view->impl->get_app_id ? view->impl->get_app_id(view) : NULL;
  return app_id && strcmp(app_id, ZNS_LOCK_APP_ID) == 0;
}

/** Straight ahead of the eyes, facing them; false before the headset says
 * where that is. */
static bool
zns_lock_front_pose(vec3 center, versor rotation)
{
  struct zn_server *server = zn_server_get_singleton();
  vec3 head, forward = {0, 0, -1};
  versor head_rotation;
  if (!zn_xr_input_get_head_pose(server->xr_input, head, head_rotation)) {
    return false;
  }
  glm_quat_rotatev(head_rotation, forward, forward);
  forward[1] = 0;
  if (glm_vec3_norm(forward) < 0.1f) glm_vec3_copy((vec3){0, 0, -1}, forward);
  glm_vec3_normalize(forward);
  glm_vec3_scale(forward, LOCK_DISTANCE, center);
  glm_vec3_add(head, center, center);
  center[1] = head[1] - LOCK_DROP;
  glm_quatv(rotation, atan2f(-forward[0], -forward[2]), (vec3){0, 1, 0});
  return true;
}

static void
zns_lock_place_panel(struct zn_shell *shell, bool glide)
{
  struct zns_view *panel = shell->lock.panel;
  if (panel == NULL) return;
  vec3 center;
  versor rotation;
  if (!zns_lock_front_pose(center, rotation)) return;
  if (glide && panel->zn_view->floating.placed) {
    zns_home_animate_pose(&shell->home, panel, center, rotation,
        LOCK_PIXEL_PER_METER, LOCK_FOLLOW_MS);
  } else {
    zn_view_set_floating_pose(
        panel->zn_view, center, rotation, LOCK_PIXEL_PER_METER);
    zn_view_commit_appearance(panel->zn_view);
  }
}

static void
zns_lock_focus_panel(struct zn_shell *shell)
{
  struct zn_server *server = zn_server_get_singleton();
  if (shell->lock.panel) {
    zn_scene_set_focused_view(server->scene, shell->lock.panel->zn_view);
  } else {
    zn_scene_set_focused_view(server->scene, NULL);
  }
}

/** Too far off to one side, or too far away, to be seen well. */
static bool
zns_lock_is_aside(vec3 center)
{
  vec3 head, forward = {0, 0, -1}, to;
  versor rotation;
  if (!zn_xr_input_get_head_pose(
          zn_server_get_singleton()->xr_input, head, rotation))
    return false;
  glm_quat_rotatev(rotation, forward, forward);
  glm_vec3_sub(center, head, to);
  forward[1] = to[1] = 0;
  float distance = glm_vec3_norm(to);
  if (glm_vec3_norm(forward) < 0.1f || distance < 0.05f) return false;
  return glm_vec3_angle(forward, to) > glm_rad(LOCK_FOLLOW_ANGLE) ||
         fabsf(distance - LOCK_DISTANCE) > 0.35f;
}

static cairo_surface_t *
zns_lock_draw_sign(bool light)
{
  int width = SIGN_WIDTH * SIGN_SCALE, height = SIGN_HEIGHT * SIGN_SCALE;
  cairo_surface_t *surface =
      cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
  cairo_t *cr = cairo_create(surface);
  double ground = light ? 0.98 : 0.155, ink = light ? 0.09 : 0.98;
  cairo_set_source_rgb(cr, ground, ground, ground);
  cairo_paint(cr);
  cairo_set_source_rgb(cr, ink, ink, ink);
  cairo_select_font_face(
      cr, "Geist", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
  cairo_set_font_size(cr, height * 0.27);
  zn_cairo_draw_text(cr, "Locked", width / 2.0, height * 0.38,
      ZN_CAIRO_ANCHOR_CENTER, ZN_CAIRO_ANCHOR_CENTER);
  cairo_select_font_face(
      cr, "Geist", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
  cairo_set_font_size(cr, height * 0.125);
  zn_cairo_draw_text(cr, "Waiting for the password box", width / 2.0,
      height * 0.68, ZN_CAIRO_ANCHOR_CENTER, ZN_CAIRO_ANCHOR_CENTER);
  cairo_destroy(cr);
  cairo_surface_flush(surface);
  return surface;
}

/** Without the panel: that it is locked, in front of the user. */
static void
zns_lock_show_sign(struct zns_lock *self)
{
  struct zn_server *server = zn_server_get_singleton();
  versor rotation;
  if (self->sign && !zns_lock_is_aside(self->sign_center)) return;
  if (!zns_lock_front_pose(self->sign_center, rotation)) return;
  if (self->sign == NULL) {
    self->sign = zna_frame_create(server->appearance_system);
    if (self->sign == NULL) return;
    cairo_surface_t *picture = zns_lock_draw_sign(server->light_theme);
    zna_frame_set_picture(self->sign, picture);
    cairo_surface_destroy(picture);
  }
  mat4 transform;
  glm_translate_make(transform, self->sign_center);
  glm_quat_rotate(transform, rotation, transform);
  glm_translate(transform, (vec3){-SIGN_WIDTH / 2.f, SIGN_HEIGHT / 2.f, 0});
  zna_frame_show(self->sign, transform, (vec2){SIGN_WIDTH, SIGN_HEIGHT},
      SIGN_DENSITY, false);
}

static void
zns_lock_hide_sign(struct zns_lock *self)
{
  if (self->sign) zna_frame_destroy(self->sign);
  self->sign = NULL;
}

/** Locked, and no panel (any more): one is started after that long. */
static void
zns_lock_wait_for_panel(struct zns_lock *self, int msec)
{
  self->missing_since_msec = zn_server_now_msec();
  if (self->respawn_timer)
    wl_event_source_timer_update(self->respawn_timer, msec);
}

static void
zns_lock_conceal(struct zn_view *view, bool concealed)
{
  if (view->floating.concealed == concealed) return;
  view->floating.concealed = concealed;
  view->appearance_damage |= ZNA_VIEW_DAMAGE_GEOMETRY;
  zn_view_commit_appearance(view);
}

static void
zns_lock_handle_focus_before_destroy(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zns_lock *self =
      zn_container_of(listener, self, focus_before_destroy_listener);
  self->focus_before = NULL;
  wl_list_remove(&self->focus_before_destroy_listener.link);
  wl_list_init(&self->focus_before_destroy_listener.link);
}

void
zns_lock_set(struct zn_shell *shell, bool locked)
{
  struct zn_server *server = zn_server_get_singleton();
  struct zns_lock *self = &shell->lock;
  char path[256];
  zns_lock_state_path(path, sizeof path);

  if (locked == server->screen_locked) {
    if (locked && self->panel == NULL) zn_hook_run("lock-screen", "on");
    return;
  }

  if (locked) {
    zns_overview_close(shell, NULL);
    zns_home_set_menu(&shell->home, false);

    // the window used last (the panel itself may already have the focus)
    wl_list_remove(&self->focus_before_destroy_listener.link);
    wl_list_init(&self->focus_before_destroy_listener.link);
    self->focus_before = NULL;
    struct zns_view *last = NULL, *candidate;
    wl_list_for_each (candidate, &shell->view_list, link) {
      if (candidate == self->panel || candidate->is_bar ||
          candidate->is_launcher || candidate->focused_at == 0 ||
          zn_view_is_absent(candidate->zn_view)) {
        continue;
      }
      if (last == NULL || candidate->focused_at > last->focused_at) {
        last = candidate;
      }
    }
    if (last) {
      self->focus_before = last->zn_view;
      wl_signal_add(&self->focus_before->events.destroy,
          &self->focus_before_destroy_listener);
    }

    server->screen_locked = true;
    struct zns_view *view;
    wl_list_for_each (view, &shell->view_list, link) {
      if (view != self->panel) zns_lock_conceal(view->zn_view, true);
    }
    zns_lock_focus_panel(shell);
    zns_lock_place_panel(shell, false);

    FILE *file = fopen(path, "w");
    if (file) fclose(file);
    zn_info("Screen locked");
    if (self->panel == NULL) {
      zn_hook_run("lock-screen", "on");
      zns_lock_wait_for_panel(self, START_MS);
    }
  } else {
    server->screen_locked = false;
    zns_lock_hide_sign(self);
    struct zns_view *view;
    wl_list_for_each (view, &shell->view_list, link) {
      zns_lock_conceal(view->zn_view, false);
    }
    unlink(path);
    struct zn_view *focus = self->focus_before;
    wl_list_remove(&self->focus_before_destroy_listener.link);
    wl_list_init(&self->focus_before_destroy_listener.link);
    self->focus_before = NULL;
    zn_scene_set_focused_view(server->scene, focus);
    server->last_activity_msec = zn_server_now_msec();
    zn_info("Screen unlocked");
  }

  // what the ray points at may now be hidden, or back
  struct zn_ray *ray = server->scene->ray;
  if (ray && ray->grab) ray->grab->impl->rebase(ray->grab);
}

void
zns_lock_handle_new_view(struct zn_shell *shell, struct zns_view *view)
{
  struct zn_server *server = zn_server_get_singleton();
  if (!zns_lock_is_panel(view->zn_view)) {
    // zn_scene conceals a window opening behind the lock before focusing it
    return;
  }
  view->zn_view->floating.chromeless = true;
  view->zn_view->floating.no_ask = true;
  view->zn_view->floating.concealed = false;
  shell->lock.panel = view;
  zns_lock_hide_sign(&shell->lock);
  if (shell->lock.respawn_timer) {
    wl_event_source_timer_update(shell->lock.respawn_timer, 0);
  }
  zns_lock_place_panel(shell, false);
  if (server->screen_locked) zns_lock_focus_panel(shell);
}

static int
zns_lock_handle_respawn(void *data)
{
  struct zn_shell *shell = data;
  struct zn_server *server = zn_server_get_singleton();
  if (!server->screen_locked || shell->lock.panel != NULL) return 0;
  zn_warn("No lock panel while locked: starting it");
  zn_hook_run("lock-screen", "on");
  wl_event_source_timer_update(shell->lock.respawn_timer, START_MS);
  return 0;
}

void
zns_lock_handle_view_destroy(struct zn_shell *shell, struct zns_view *view)
{
  if (shell->lock.panel != view) return;
  shell->lock.panel = NULL;
  if (zn_server_get_singleton()->screen_locked)
    zns_lock_wait_for_panel(&shell->lock, RESPAWN_MS);
}

void
zns_lock_follow_head(struct zn_shell *shell)
{
  struct zns_lock *self = &shell->lock;
  struct zns_view *panel = self->panel;
  if (!zn_server_get_singleton()->screen_locked) return;
  if (panel == NULL) {
    if (zn_server_now_msec() - self->missing_since_msec > SIGN_AFTER_MS)
      zns_lock_show_sign(self);
    return;
  }
  if (!panel->zn_view->floating.placed)
    zns_lock_place_panel(shell, false);
  else if (!panel->animation.active &&
           zns_lock_is_aside(panel->zn_view->floating.center))
    zns_lock_place_panel(shell, true);
}

static int
zns_lock_handle_idle_timer(void *data)
{
  struct zn_shell *shell = data;
  struct zn_server *server = zn_server_get_singleton();
  wl_event_source_timer_update(shell->lock.idle_timer, IDLE_CHECK_MS);
  if (shell->lock.idle_minutes <= 0 || server->screen_locked) return 0;
  if (shell->home.theatre) return 0;  // a film playing: no locking
  if (zn_server_idle_inhibited()) {  // a video plays: idle counts from its end
    server->last_activity_msec = zn_server_now_msec();
    return 0;
  }
  int64_t idle = zn_server_now_msec() - server->last_activity_msec;
  if (idle >= (int64_t)shell->lock.idle_minutes * 60000) {
    zn_info("Idle for %d min: locking", shell->lock.idle_minutes);
    zns_lock_set(shell, true);
  }
  return 0;
}

void
zns_lock_set_idle_minutes(struct zn_shell *shell, int minutes)
{
  struct zn_server *server = zn_server_get_singleton();
  if (minutes < 0) minutes = 0;
  // the bar says it again each time it starts: that isn't you doing something
  if (minutes == shell->lock.idle_minutes) return;
  shell->lock.idle_minutes = minutes;
  server->last_activity_msec = zn_server_now_msec();
  zn_info("Idle lock: %d min (0 never)", shell->lock.idle_minutes);
}

static void
zns_lock_handle_super_l(uint32_t time_msec, uint32_t key, void *data)
{
  UNUSED(time_msec);
  UNUSED(key);
  struct zn_shell *shell = data;
  if (!shell->settings.no_lock) zns_lock_set(shell, true);
}

void
zns_lock_setup_keybindings(struct zn_shell *shell)
{
  struct zn_server *server = zn_server_get_singleton();
  zn_input_manager_add_key_binding(server->input_manager, KEY_L,
      WLR_MODIFIER_LOGO, zns_lock_handle_super_l, shell);
}

void
zns_lock_init(struct zn_shell *shell, struct wl_event_loop *loop)
{
  struct zn_server *server = zn_server_get_singleton();
  struct zns_lock *self = &shell->lock;
  self->panel = NULL;
  self->focus_before = NULL;
  self->idle_minutes = 0;  // the session sets it ("idle-lock N")
  wl_list_init(&self->focus_before_destroy_listener.link);
  self->focus_before_destroy_listener.notify =
      zns_lock_handle_focus_before_destroy;
  server->last_activity_msec = zn_server_now_msec();
  self->idle_timer =
      wl_event_loop_add_timer(loop, zns_lock_handle_idle_timer, shell);
  if (self->idle_timer) {
    wl_event_source_timer_update(self->idle_timer, IDLE_CHECK_MS);
  }
  self->respawn_timer =
      wl_event_loop_add_timer(loop, zns_lock_handle_respawn, shell);

  char path[256];  // Zen went down while it was locked: it still is
  zns_lock_state_path(path, sizeof path);
  if (access(path, F_OK) == 0) {
    zn_info("Still locked");
    server->screen_locked = true;
    zns_lock_wait_for_panel(self, RESPAWN_MS);
  }
}

void
zns_lock_fini(struct zn_shell *shell)
{
  struct zns_lock *self = &shell->lock;
  wl_list_remove(&self->focus_before_destroy_listener.link);
  zns_lock_hide_sign(self);
  if (self->idle_timer) wl_event_source_remove(self->idle_timer);
  if (self->respawn_timer) wl_event_source_remove(self->respawn_timer);
  char path[256];
  zns_lock_state_path(path, sizeof path);
  unlink(path);
}
