#include "zns/shell.h"

#include <cglm/quat.h>
#include <float.h>
#include <zen-common.h>
#include <linux/input.h>
#include <wlr/types/wlr_server_decoration.h>
#include <wlr/types/wlr_xdg_activation_v1.h>
#include <wlr/types/wlr_xdg_decoration_v1.h>
#include <zwnr/bounded.h>

#include "zen/board.h"
#include "zen/cursor.h"
#include "zen/input/input-manager.h"
#include "zen/scene.h"
#include "zen/hook.h"
#include "zen/server.h"
#include "zen/virtual-object.h"
#include "zns/board.h"
#include "zns/bounded.h"
#include "zns/expansive.h"
#include "zns/frame.h"
#include "zns/seat-capsule.h"
#include "zns/view.h"
#include "zns/window-list.h"
#include "zen/xr-input.h"

// Wait up to this long for the headset's pose before placing windows.
#define PLACE_VIEWS_RETRY_MS 100
#define PLACE_VIEWS_MAX_ATTEMPTS 30

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
bool
zn_shell_root_ray_cast(void *user_data, vec3 origin, vec3 direction,
    mat4 transform, float *distance)
{
  return false;
}

static bool
zn_shell_root_ray_motion(
    void *user_data, vec3 origin, vec3 direction, uint32_t time_msec)
{
  return true;
}

static bool
zn_shell_root_ray_enter(void *user_data, vec3 origin, vec3 direction)
{
  return true;
}

static bool
zn_shell_root_ray_leave(void *user_data)
{
  return true;
}

static bool
zn_shell_root_ray_button(void *user_data, uint32_t time_msec, uint32_t button,
    enum wlr_button_state state)
{
  return true;
}

static bool
zn_shell_root_ray_axis(void *user_data, uint32_t time_msec,
    enum wlr_axis_source source, enum wlr_axis_orientation orientation,
    double delta, int32_t delta_discrete)
{
  return true;
}

static bool
zn_shell_root_ray_frame(void *user_data)
{
  return true;
}
#pragma GCC diagnostic pop

static const struct zns_node_interface node_implementation = {
    .ray_cast = zn_shell_root_ray_cast,
    .ray_motion = zn_shell_root_ray_motion,
    .ray_enter = zn_shell_root_ray_enter,
    .ray_leave = zn_shell_root_ray_leave,
    .ray_button = zn_shell_root_ray_button,
    .ray_axis = zn_shell_root_ray_axis,
    .ray_frame = zn_shell_root_ray_frame,
};

static void
zn_shell_set_ray_focus_node(struct zn_shell *self, struct zns_node *node)
{
  if (self->ray_focus) {
    wl_list_remove(&self->ray_focus_node_destroy_listener.link);
    wl_list_init(&self->ray_focus_node_destroy_listener.link);
  }

  if (node) {
    wl_signal_add(
        &node->events.destroy, &self->ray_focus_node_destroy_listener);
  }

  self->ray_focus = node;
}

void
zn_shell_ray_enter(
    struct zn_shell *self, struct zns_node *node, vec3 origin, vec3 direction)
{
  if (self->ray_focus == node) return;

  if (self->ray_focus) {
    zns_node_ray_leave(self->ray_focus);
  }

  zn_shell_set_ray_focus_node(self, node);

  zns_node_ray_enter(node, origin, direction);
}

void
zn_shell_ray_clear_focus(struct zn_shell *self)
{
  if (self->ray_focus == NULL) return;

  zns_node_ray_leave(self->ray_focus);
  zn_shell_set_ray_focus_node(self, NULL);
}

static void
zn_shell_place_unplaced_views(struct zn_shell *self)
{
  struct zns_view *view;
  // the bar first: the others open clear of it
  wl_list_for_each_reverse (view, &self->view_list, link) {
    if (view->is_bar && !view->zn_view->floating.placed) {
      zns_view_place_in_front(view);
    }
  }
  wl_list_for_each_reverse (view, &self->view_list, link) {  // oldest first
    if (!view->zn_view->floating.placed) zns_view_place_in_front(view);
  }
}

static int
zn_shell_handle_place_views_timer(void *data)
{
  struct zn_shell *self = data;
  struct zn_server *server = zn_server_get_singleton();
  vec3 head;
  versor rotation;

  if (server->display_system != ZN_DISPLAY_SYSTEM_IMMERSIVE) return 0;

  bool has_head = zn_xr_input_get_head_pose(server->xr_input, head, rotation);
  if (has_head || ++self->place_views_attempts >= PLACE_VIEWS_MAX_ATTEMPTS) {
    zn_shell_place_unplaced_views(self);
  } else {
    wl_event_source_timer_update(
        self->place_views_timer, PLACE_VIEWS_RETRY_MS);
  }

  return 0;
}

static void
zn_shell_handle_new_view(struct wl_listener *listener, void *data)
{
  struct zn_shell *self = zn_container_of(listener, self, new_view_listener);
  struct zn_server *server = zn_server_get_singleton();
  struct zn_view *zn_view = data;

  struct zns_view *view = zns_view_create(zn_view);
  if (view == NULL) return;
  view->workspace = self->desktop.current;
  struct zns_view *parent = zns_view_get_parent(view);
  if (parent) {  // a dialog: where its window is
    view->workspace = parent->workspace;
    view->sticky = parent->sticky;
  }
  zns_panels_handle_new_view(view);
  view->attention = zns_focus_waits(self, zn_view);
  zns_alive_ask(view);

  if (zns_home_is_launcher(zn_view)) {
    view->is_launcher = true;
    zn_view->floating.chromeless = true;
  }
  if (zns_home_is_assistant(zn_view)) {
    // The Atrium panel is an ordinary window (placed, moved, resized,
    // tiled like any app); only asking it about itself makes no sense.
    zn_view->floating.no_ask = true;
    zns_home_dock_new_agent(&self->home, view);  // its place on the bar
  }
  if (zns_home_is_bar(zn_view)) {
    view->is_bar = true;
    zn_view->floating.chromeless = true;
  }
  zns_lock_handle_new_view(self, view);
  zns_frame_update(view);
  if (self->lock.panel == view) return;  // placed by the lock

  if (server->display_system == ZN_DISPLAY_SYSTEM_IMMERSIVE) {
    vec3 head;
    versor rotation;
    if (zn_xr_input_get_head_pose(server->xr_input, head, rotation)) {
      zns_view_place_in_front(view);
    } else {
      // too early in the VR session: the timer places it
      self->place_views_attempts = 0;
      wl_event_source_timer_update(
          self->place_views_timer, PLACE_VIEWS_RETRY_MS);
    }
  }
  if (view->attention) zns_desktop_lower(self, view);  // not over what is used
  if (view->is_launcher)
    zns_switcher_handle_launcher(self);
  else
    zns_overview_handle_new_view(self, view);
}

static void
zn_shell_handle_display_system_changed(struct wl_listener *listener, void *data)
{
  struct zn_shell *self =
      zn_container_of(listener, self, display_system_changed_listener);
  struct zn_server *server = zn_server_get_singleton();
  struct zn_ray *ray = server->scene->ray;
  struct zn_cursor *cursor = server->scene->cursor;
  enum zn_display_system_state *display_system = data;

  if (*display_system == ZN_DISPLAY_SYSTEM_SCREEN) {
    struct zn_board *board = cursor->grab->cursor->board;
    double x = cursor->x;
    double y = cursor->y;
    zn_ray_end_grab(ray);
    cursor->grab->impl->enter(cursor->grab, board, x, y);
    zns_home_show_bar(&self->home);
  } else {
    cursor->grab->impl->leave(cursor->grab);
    ray->grab->impl->rebase(ray->grab);

    // Windows not yet placed in VR appear in front of the user.
    self->place_views_attempts = 0;
    wl_event_source_timer_update(self->place_views_timer, PLACE_VIEWS_RETRY_MS);
  }
}

static void
zn_shell_handle_new_bounded(struct wl_listener *listener, void *data)
{
  struct zn_shell *self = zn_container_of(listener, self, new_bounded_listener);

  struct zwnr_bounded *zwnr_bounded = data;

  (void)zns_bounded_create(zwnr_bounded);
}

static void
zn_shell_handle_new_expansive(struct wl_listener *listener, void *data)
{
  struct zn_shell *self =
      zn_container_of(listener, self, new_expansive_listener);

  struct zwnr_expansive *zwnr_expansive = data;

  (void)zns_expansive_create(zwnr_expansive);
}

static void
zn_shell_handle_new_board(struct wl_listener *listener, void *data)
{
  struct zn_shell *self = zn_container_of(listener, self, new_board_listener);

  struct zn_board *zn_board = data;

  struct zns_board *zns_board = zns_board_create(zn_board);

  zns_seat_capsule_add_board(self->seat_capsule, zns_board);
}

static void
zn_shell_handle_focus_node_destroy(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_shell *self =
      zn_container_of(listener, self, ray_focus_node_destroy_listener);

  zn_shell_set_ray_focus_node(self, NULL);
}

void
zn_shell_rearrange_board(struct zn_shell *self)
{
  zns_seat_capsule_rearrange(self->seat_capsule);
}

struct zn_ray_grab *
zn_shell_get_default_grab(struct zn_shell *self)
{
  return &self->default_grab.base;
}

/** An app asks for one of its windows (or another app's, with a token it
 * was handed) to come forward: focus it and bring it in front of the user,
 * like clicking a link bringing the browser up. */
static void
zn_shell_handle_xdg_activation_request(struct wl_listener *listener, void *data)
{
  struct zn_shell *self =
      zn_container_of(listener, self, xdg_activation_request_listener);
  struct wlr_xdg_activation_v1_request_activate_event *event = data;

  struct zns_view *view;
  wl_list_for_each (view, &self->view_list, link) {
    if (view->zn_view->surface != event->surface) continue;
    zn_shell_request_activate(self, view->zn_view, event->token);
    return;
  }
}

static void
zn_shell_handle_new_toplevel_decoration(struct wl_listener *listener, void *data)
{
  UNUSED(listener);
  struct wlr_xdg_toplevel_decoration_v1 *decoration = data;
  wlr_xdg_toplevel_decoration_v1_set_mode(
      decoration, WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
}

struct zn_shell *
zn_shell_create(struct wl_display *display, struct zn_scene *scene)
{
  struct zn_shell *self;

  self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    goto err;
  }

  self->zwnr_shell = zwnr_shell_create(display);
  if (self->zwnr_shell == NULL) {
    zn_error("Failed to create zwnr_shell");
    goto err_free;
  }

  self->seat_capsule = zns_seat_capsule_create();
  if (self->seat_capsule == NULL) {
    zn_error("Failed to create a seat capsule");
    goto err_zwnr_shell;
  }

  self->root = zns_node_create(NULL, self, &node_implementation, ZNS_NODE_ROOT);
  if (self->root == NULL) {
    zn_error("Failed to create zns_node");
    goto err_seat_capsule;
  }

  zns_default_ray_grab_init(&self->default_grab, self);

  struct zn_server *server = zn_server_get_singleton();

  wl_list_init(&self->view_list);
  zns_settings_init(&self->settings);

  zns_home_init(&self->home, server->loop);
  zns_lock_init(self, server->loop);

  self->window_list = zns_window_list_create(server->loop);

  self->place_views_timer = wl_event_loop_add_timer(
      server->loop, zn_shell_handle_place_views_timer, self);
  if (self->place_views_timer == NULL) {
    zn_error("Failed to create a timer");
    goto err_root;
  }

  self->new_view_listener.notify = zn_shell_handle_new_view;
  wl_signal_add(&scene->events.new_view, &self->new_view_listener);

  wl_list_init(&self->xdg_activation_request_listener.link);
  self->xdg_activation = wlr_xdg_activation_v1_create(display);
  if (self->xdg_activation) {
    self->xdg_activation_request_listener.notify =
        zn_shell_handle_xdg_activation_request;
    wl_signal_add(&self->xdg_activation->events.request_activate,
        &self->xdg_activation_request_listener);
  }

  wl_list_init(&self->new_toplevel_decoration_listener.link);
  self->xdg_decoration_manager = wlr_xdg_decoration_manager_v1_create(display);
  if (self->xdg_decoration_manager) {
    self->new_toplevel_decoration_listener.notify =
        zn_shell_handle_new_toplevel_decoration;
    wl_signal_add(&self->xdg_decoration_manager->events.new_toplevel_decoration,
        &self->new_toplevel_decoration_listener);
  }
  self->server_decoration_manager = wlr_server_decoration_manager_create(display);
  if (self->server_decoration_manager) {
    wlr_server_decoration_manager_set_default_mode(
        self->server_decoration_manager, WLR_SERVER_DECORATION_MANAGER_MODE_SERVER);
  }

  self->new_bounded_listener.notify = zn_shell_handle_new_bounded;
  wl_signal_add(
      &self->zwnr_shell->events.new_bounded, &self->new_bounded_listener);

  self->new_expansive_listener.notify = zn_shell_handle_new_expansive;
  wl_signal_add(
      &self->zwnr_shell->events.new_expansive, &self->new_expansive_listener);

  self->new_board_listener.notify = zn_shell_handle_new_board;
  wl_signal_add(&scene->events.new_board, &self->new_board_listener);

  self->display_system_changed_listener.notify =
      zn_shell_handle_display_system_changed;
  wl_signal_add(&server->events.display_system_changed,
      &self->display_system_changed_listener);

  self->ray_focus_node_destroy_listener.notify =
      zn_shell_handle_focus_node_destroy;
  wl_list_init(&self->ray_focus_node_destroy_listener.link);

  return self;

err_root:
  zns_node_destroy(self->root);

err_seat_capsule:
  zns_seat_capsule_destroy(self->seat_capsule);

err_zwnr_shell:
  zwnr_shell_destroy(self->zwnr_shell);

err_free:
  free(self);

err:
  return NULL;
}

static void
zn_shell_handle_tiling_binding(uint32_t time_msec, uint32_t key, void *data)
{
  UNUSED(time_msec);
  UNUSED(key);
  zns_tiling_toggle(data);
}

static void
zn_shell_spin_point(versor turn, vec3 pivot, vec3 point)
{
  vec3 offset = {point[0] - pivot[0], 0, point[2] - pivot[2]};
  glm_quat_rotatev(turn, offset, offset);
  point[0] = pivot[0] + offset[0];
  point[2] = pivot[2] + offset[2];
}

void
zn_shell_spin(struct zn_shell *self, vec3 pivot, float angle)
{
  versor turn;
  glm_quatv(turn, angle, (vec3){0, 1, 0});

  struct zns_view *view;
  wl_list_for_each (view, &self->view_list, link) {
    struct zn_view *zn_view = view->zn_view;
    if (!zn_view->floating.placed || zn_view->floating.locked) continue;
    if (view->is_bar || zns_home_is_docked(view) ||
        (zns_view_goes_with_you(view) && !view->panel.moved))
      continue;  // with the user
    zn_shell_spin_point(turn, pivot, view->panel.eyes);
    zn_shell_spin_point(turn, pivot, view->panel.aim);

    vec3 center;
    glm_vec3_copy(zn_view->floating.center, center);
    zn_shell_spin_point(turn, pivot, center);
    if (view->pushed) zn_shell_spin_point(turn, pivot, view->rest_center);
    if (view->lift.on) zn_shell_spin_point(turn, pivot, view->lift.center);
    if (view->animation.active) {
      zn_shell_spin_point(turn, pivot, view->animation.from);
      zn_shell_spin_point(turn, pivot, view->animation.to);
      versor from, to;
      glm_quat_mul(turn, view->animation.turn_from, from);
      glm_quat_mul(turn, view->animation.turn_to, to);
      glm_quat_copy(from, view->animation.turn_from);
      glm_quat_copy(to, view->animation.turn_to);
    }

    versor rotation;
    glm_quat_mul(turn, zn_view->floating.rotation, rotation);
    glm_quat_normalize(rotation);
    zn_view_set_floating_pose(
        zn_view, center, rotation, zn_view->floating.pixel_per_meter);
    zn_view_commit_appearance(zn_view);
  }
}

void
zn_shell_follow_head(struct zn_shell *self)
{
  zns_home_follow_head(&self->home);
  zns_lock_follow_head(self);
  zns_dialogs_follow(self);
  zns_panels_follow(self);
}

bool
zn_shell_grab_bar(struct zn_shell *self, vec3 origin, vec3 direction)
{
  return zns_home_bar_grab(&self->home, origin, direction);
}

void
zn_shell_drag_bar(struct zn_shell *self, vec3 direction)
{
  zns_home_bar_drag(&self->home, direction);
}

void
zn_shell_release_bar(struct zn_shell *self)
{
  zns_home_bar_release(&self->home);
}

/** Super+F: the focused window goes into theatre, or back out of it. The
 * way out that doesn't depend on the app (some never leave fullscreen) */
static void
zn_shell_handle_theatre_binding(uint32_t time_msec, uint32_t key, void *data)
{
  UNUSED(time_msec);
  UNUSED(key);
  struct zn_shell *self = data;
  struct zn_server *server = zn_server_get_singleton();
  if (server->display_system != ZN_DISPLAY_SYSTEM_IMMERSIVE) return;
  struct zn_view *focused = server->scene->focused_view;
  if (focused == NULL) return;
  struct zns_view *view;
  wl_list_for_each (view, &self->view_list, link) {
    if (view->zn_view != focused) continue;
    if (view->is_bar || view->is_launcher || zns_home_is_docked(view)) return;
    bool on = !focused->fullscreen.active;
    zns_home_set_theatre(&self->home, view, on);
    zns_tiling_schedule(self);
    zn_info("Theatre %s (Super+F)", on ? "on" : "off");
    return;
  }
}

static void
zn_shell_handle_emoji_binding(uint32_t time_msec, uint32_t key, void *data)
{
  UNUSED(time_msec);
  UNUSED(key);
  UNUSED(data);
  zn_hook_run("emoji", NULL);
}

void
zn_shell_setup_keybindings(struct zn_shell *self)
{
  struct zn_server *server = zn_server_get_singleton();
  zn_input_manager_add_key_binding(server->input_manager, KEY_T,
      WLR_MODIFIER_LOGO, zn_shell_handle_tiling_binding, self);
  zn_input_manager_add_key_binding(server->input_manager, KEY_F,
      WLR_MODIFIER_LOGO, zn_shell_handle_theatre_binding, self);
  zns_switcher_setup_keybindings(self);
  zns_lock_setup_keybindings(self);
  // the emoji picker, as on Ubuntu (Super+.) and Windows (Super+. / Super+;)
  zn_input_manager_add_key_binding(server->input_manager, KEY_DOT,
      WLR_MODIFIER_LOGO, zn_shell_handle_emoji_binding, self);
  zn_input_manager_add_key_binding(server->input_manager, KEY_SEMICOLON,
      WLR_MODIFIER_LOGO, zn_shell_handle_emoji_binding, self);
  zns_focus_init(self);
  zns_pointer_init(self);
  zns_shortcuts_init(self);  // last: these win
}

void
zn_shell_command(struct zn_shell *self, const char *line)
{
  zns_window_list_command(self->window_list, line);
}

struct zn_view *
zn_shell_find_view(struct zn_shell *self, unsigned long id)
{
  UNUSED(self);
  struct zns_view *view = zns_window_list_find(id);
  return view ? view->zn_view : NULL;
}

void
zn_shell_destroy(struct zn_shell *self)
{
  struct zns_view *view, *tmp;
  wl_list_for_each_safe (view, tmp, &self->view_list, link) {
    zns_view_destroy(view);
  }
  wl_event_source_remove(self->place_views_timer);
  zns_window_list_destroy(self->window_list);
  zns_shortcuts_fini(self);
  zns_focus_fini(self);
  zns_pointer_fini(self);
  zns_alive_fini(self);
  zns_arrows_fini(self);
  zns_snap_ghost_show(self, NULL, ZNS_SNAP_NONE);
  zns_desktop_fini(self);
  zns_tiling_fini(&self->tiling);
  zns_switcher_fini(self);
  zns_strip_fini(self);
  zns_lock_fini(self);
  zns_home_fini(&self->home);
  wl_list_remove(&self->new_view_listener.link);
  wl_list_remove(&self->xdg_activation_request_listener.link);
  wl_list_remove(&self->new_toplevel_decoration_listener.link);

  zns_default_ray_grab_fini(&self->default_grab);
  wl_list_remove(&self->new_board_listener.link);
  wl_list_remove(&self->new_expansive_listener.link);
  wl_list_remove(&self->new_bounded_listener.link);
  wl_list_remove(&self->display_system_changed_listener.link);
  wl_list_remove(&self->ray_focus_node_destroy_listener.link);
  zns_node_destroy(self->root);
  zns_seat_capsule_destroy(self->seat_capsule);
  zwnr_shell_destroy(self->zwnr_shell);
  free(self);
}
