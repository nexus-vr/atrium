#include "zns/ray-grab/default.h"

#include <cglm/vec3.h>
#include <linux/input-event-codes.h>
#include <wlr/types/wlr_keyboard.h>
#include <zen-common.h>
#include <zwin-protocol.h>

#include "zen/appearance/ray.h"
#include "zen/hook.h"
#include "zen/scene.h"
#include "zen/server.h"
#include "zen/virtual-object.h"
#include "zns/bounded.h"
#include "zns/frame.h"
#include "zns/ray-grab/down.h"
#include "zns/home.h"
#include "zns/shell.h"
#include "zns/overview.h"
#include "zns/view.h"

#define HELD \
  (WLR_MODIFIER_LOGO | WLR_MODIFIER_ALT | WLR_MODIFIER_CTRL | \
      WLR_MODIFIER_SHIFT)

void
zns_ray_grab_move(
    struct zn_ray *ray, vec3 origin, float polar, float azimuthal)
{
  vec3 next_origin;
  glm_vec3_add(ray->origin, origin, next_origin);
  float around = fmodf(ray->angle.azimuthal + azimuthal, 2 * GLM_PIf);
  zn_ray_move(ray, next_origin,
      glm_clamp(ray->angle.polar + polar, 0, GLM_PIf),
      around < 0 ? around + 2 * GLM_PIf : around);
}

void
zns_ray_grab_refresh(void)
{
  struct zn_ray *ray = zn_server_get_singleton()->scene->ray;
  if (ray && ray->grab && ray->grab == ray->default_grab)
    ray->grab->impl->rebase(ray->grab);
}

/**
 * @param bounded is nullable
 */
static void
zns_default_ray_grab_focus(
    struct zns_default_ray_grab *self, struct zns_node *node)
{
  if (node) {
    zn_shell_ray_enter(
        self->shell, node, self->base.ray->origin, self->base.ray->direction);
  } else {
    zn_shell_ray_clear_focus(self->shell);
  }
}

static void
zns_default_ray_grab_motion_relative(struct zn_ray_grab *grab_base, vec3 origin,
    float polar, float azimuthal, uint32_t time_msec)
{
  struct zns_default_ray_grab *self = zn_container_of(grab_base, self, base);
  struct zns_node *node, *before = self->shell->ray_focus;
  vec3 last_origin, last_direction;
  glm_vec3_copy(self->base.ray->origin, last_origin);
  glm_vec3_copy(self->base.ray->direction, last_direction);

  zns_ray_grab_move(self->base.ray, origin, polar, azimuthal);

  float distance = FLT_MAX;
  mat4 identity = GLM_MAT4_IDENTITY_INIT;
  node = zns_node_ray_cast(self->shell->root, self->base.ray->origin,
      self->base.ray->direction, identity, &distance);

  zn_ray_set_length(self->base.ray, node ? distance : DEFAULT_RAY_LENGTH);

  zna_ray_commit(self->base.ray->appearance);

  zns_default_ray_grab_focus(self, node);

  // the ray went there: it isn't that something else came under it
  if (node != before &&
      node != zns_node_ray_cast(self->shell->root, last_origin, last_direction,
                  identity, &(float){FLT_MAX}))
    zns_focus_follow_ray(self->shell, node);

  if (self->shell->ray_focus) {
    zns_node_ray_motion(self->shell->ray_focus, self->base.ray->origin,
        self->base.ray->direction, time_msec);
  }
}

/** Super (or the key chosen for it) held and a press anywhere on a window:
 * carries it (left), resizes it from there (middle) or opens its menu (right).
 * The app doesn't notice. */
static bool
zns_default_ray_grab_run_modified(
    struct zns_default_ray_grab *self, uint32_t button)
{
  static const uint32_t keys[] = {0, WLR_MODIFIER_LOGO, WLR_MODIFIER_ALT};
  uint32_t key = keys[self->shell->settings.window_key];
  struct zn_server *server = zn_server_get_singleton();
  struct zns_node *node = self->shell->ray_focus;
  struct wlr_keyboard *keyboard =
      wlr_seat_get_keyboard(server->input_manager->seat->wlr_seat);
  if (keyboard == NULL || node->type != ZNS_NODE_VIEW ||
      server->screen_locked || key == 0 ||
      (wlr_keyboard_get_modifiers(keyboard) & HELD) != key)
    return false;
  struct zns_view *view = node->user_data;
  if (view->is_bar || view->is_launcher || zns_overview_has(view)) return false;
  if (button == BTN_LEFT) {
    zn_shell_command(self->shell, "carry");
  } else {
    zn_scene_set_focused_view(server->scene, view->zn_view);
    zns_frame_press_content(
        view, (button == BTN_RIGHT) == self->shell->settings.resize_with_right);
  }
  return true;
}

static void
zns_default_ray_grab_button(struct zn_ray_grab *grab_base, uint32_t time_msec,
    uint32_t button, enum wlr_button_state state)
{
  struct zns_default_ray_grab *self = zn_container_of(grab_base, self, base);
  struct zn_server *server = zn_server_get_singleton();

  self->button_state = state;
  bool first_press = state == WLR_BUTTON_PRESSED &&
                     server->input_manager->seat->pressing_button_count == 1;
  bool dismissed = false;
  // what a press began sees to its release; this one's went elsewhere
  if (state == WLR_BUTTON_RELEASED &&
      !server->input_manager->seat->wlr_seat->drag)
    return;
  if (self->shell->arrows.view) {  // a window moved by the stick stays there
    zns_arrows_end(self->shell, true);
    return;
  }
  if (state == WLR_BUTTON_PRESSED)
    self->shell->desktop.clicked_msec = zn_server_now_msec();

  if (first_press) {
    // what is there now: a window may have come under a ray that kept still
    zns_default_ray_grab_motion_relative(
        grab_base, GLM_VEC3_ZERO, 0, 0, time_msec);
    zns_home_click_away(&self->shell->home, self->shell->ray_focus);
    // clicking anything but the overview's windows and workspaces dismisses it
    // (aside from the bar, whose own overview button closes it, and keys to
    // type with)
    struct zns_node *focus = self->shell->ray_focus;
    struct zns_view *view = focus && focus->type == ZNS_NODE_VIEW
                                ? focus->user_data
                                : NULL;
    if (view && view->zn_view == self->shell->focus.lent)
      self->shell->focus.lent = NULL;  // clicked: it comes in front
    if (view) zns_alive_ask(view);
    if (!(focus && focus->type == ZNS_NODE_STRIP) &&
        !(view && (zns_overview_has(view) || view->is_bar ||
                      !zns_view_takes_keyboard(view)))) {
      dismissed = zns_overview_is_open(self->shell);
      zns_overview_close(self->shell, NULL);
    }
  }

  if (self->shell->ray_focus == NULL) {
    if (first_press && button == BTN_RIGHT && !server->screen_locked &&
        !dismissed)
      zn_hook_run("shortcut", "desktop-menu");
    return;
  }

  if (first_press && zns_default_ray_grab_run_modified(self, button)) return;

  if (first_press) {
    zns_down_ray_grab_start(self->base.ray, self->shell->ray_focus);
  }

  zns_node_ray_button(self->shell->ray_focus, time_msec, button, state);
}

static void
zns_default_ray_grab_axis(struct zn_ray_grab *grab_base, uint32_t time_msec,
    enum wlr_axis_source source, enum wlr_axis_orientation orientation,
    double delta, int32_t delta_discrete)
{
  struct zns_default_ray_grab *self = zn_container_of(grab_base, self, base);

  if (self->shell->arrows.view) {
    bool upright = orientation == WLR_AXIS_ORIENTATION_VERTICAL;
    zns_arrows_push(self->shell, upright ? 0 : delta, upright ? delta : 0);
    return;
  }

  if (self->shell->ray_focus == NULL) return;

  zns_node_ray_axis(self->shell->ray_focus, time_msec, source, orientation,
      delta, delta_discrete);
}

static void
zns_default_ray_grab_frame(struct zn_ray_grab *grab_base)
{
  struct zns_default_ray_grab *self = zn_container_of(grab_base, self, base);

  if (self->shell->ray_focus == NULL) return;

  zns_node_ray_frame(self->shell->ray_focus);
}

static void
zns_default_ray_grab_rebase(struct zn_ray_grab *grab_base)
{
  zns_default_ray_grab_motion_relative(
      grab_base, GLM_VEC3_ZERO, 0, 0, zn_server_now_msec());
}

static void
zns_default_ray_grab_cancel(struct zn_ray_grab *grab_base)
{
  UNUSED(grab_base);
}

static const struct zn_ray_grab_interface implementation = {
    .motion_relative = zns_default_ray_grab_motion_relative,
    .button = zns_default_ray_grab_button,
    .axis = zns_default_ray_grab_axis,
    .frame = zns_default_ray_grab_frame,
    .rebase = zns_default_ray_grab_rebase,
    .cancel = zns_default_ray_grab_cancel,
};

struct zns_default_ray_grab *
zns_default_ray_grab_get(struct zn_ray_grab *grab)
{
  if (grab->impl != &implementation) return NULL;
  struct zns_default_ray_grab *self;

  self = zn_container_of(grab, self, base);

  return self;
}

void
zns_default_ray_grab_init(
    struct zns_default_ray_grab *self, struct zn_shell *shell)
{
  self->base.impl = &implementation;
  self->shell = shell;
}

void
zns_default_ray_grab_fini(struct zns_default_ray_grab *self)
{
  UNUSED(self);
}
