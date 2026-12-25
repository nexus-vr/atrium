#include "zns/ray-grab/picture.h"

#include <cglm/quat.h>
#include <cglm/vec3.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <zen-common.h>

#include "zen/appearance/ray.h"
#include "zen/input/input-manager.h"
#include "zen/input/seat.h"
#include "zen/server.h"
#include "zns/home.h"
#include "zns/shell.h"

#define CARRIED_DISTANCE 0.04f  // meters; less is a click that wasn't steady
#define HANG_SCALE 0.55f
#define HANG_GAP 0.02f  // meters between the tip and the picture
#define HANG_NEARER 0.09f  // than the other pictures
#define HANG_MSEC 160.f

static void
zns_picture_ray_grab_apply(struct zns_picture_ray_grab *self)
{
  struct zn_shell *shell = zn_server_get_singleton()->shell;
  struct zn_ray *ray = self->base.ray;
  struct zn_view *view = self->view->zn_view;
  zn_ray_set_length(ray, self->distance);
  zna_ray_commit(ray->appearance);

  vec3 tip, offset, center, to_user;
  zn_ray_get_tip(ray, tip);
  if (self->carried_msec == 0) {
    if (shell->overview.mode != ZNS_OVERVIEW_BROWSE ||
        glm_vec3_distance(tip, self->start_tip) < CARRIED_DISTANCE)
      return;
    self->carried_msec = zn_server_now_msec();
    self->view->held = true;
    zns_home_release_view(self->view);
    glm_vec3_sub(view->floating.center, tip, self->start_offset);
    self->start_pixel_per_meter = view->floating.pixel_per_meter;
  }

  float t =
      fminf((zn_server_now_msec() - self->carried_msec) / HANG_MSEC, 1.f);
  if (!shell->settings.animations) t = 1.f;
  float ppm = self->start_pixel_per_meter / (1.f - t * (1.f - HANG_SCALE));
  float half = view->floating.size[1] * view->floating.pixel_per_meter / ppm / 2;
  vec3 hanging = {0, -half - HANG_GAP, 0};
  glm_vec3_muladds(ray->direction, -HANG_NEARER, hanging);
  glm_vec3_lerp(self->start_offset, hanging, t, offset);
  glm_vec3_add(tip, offset, center);
  versor rotation;
  glm_vec3_sub(ray->origin, tip, to_user);
  glm_quatv(rotation, atan2f(to_user[0], to_user[2]), (vec3){0, 1, 0});
  zn_view_set_floating_pose(view, center, rotation, ppm);
  zn_view_commit_appearance(view);
  zns_dialogs_follow(shell);
  zns_strip_point(shell, ray->origin, ray->direction);
}

static void
zns_picture_ray_grab_motion_relative(struct zn_ray_grab *grab_base,
    vec3 origin, float polar, float azimuthal, uint32_t time_msec)
{
  UNUSED(time_msec);
  struct zns_picture_ray_grab *self = zn_container_of(grab_base, self, base);
  zns_ray_grab_move(self->base.ray, origin, polar, azimuthal);
  if (self->view->overview.in)
    zns_picture_ray_grab_apply(self);
  else  // the overview has closed meanwhile
    zn_ray_end_grab(self->base.ray);
}

static void
zns_picture_ray_grab_button(struct zn_ray_grab *grab_base, uint32_t time_msec,
    uint32_t button, enum wlr_button_state state)
{
  UNUSED(time_msec);
  struct zns_picture_ray_grab *self = zn_container_of(grab_base, self, base);
  struct zn_shell *shell = zn_server_get_singleton()->shell;
  struct zn_ray *ray = self->base.ray;
  struct zns_view *view = self->view;
  bool carried = self->carried_msec != 0;
  if (state != WLR_BUTTON_RELEASED || button != BTN_LEFT) return;

  int over = zns_strip_point(shell, ray->origin, ray->direction);
  zn_ray_end_grab(ray);
  if (!carried)
    zns_overview_pick(shell, view);
  else if (over >= 0 && over != shell->desktop.current && view->overview.in)
    zns_desktop_move_to_workspace(shell, view, over, false);
}

static void
zns_picture_ray_grab_axis(struct zn_ray_grab *grab_base, uint32_t time_msec,
    enum wlr_axis_source source, enum wlr_axis_orientation orientation,
    double delta, int32_t delta_discrete)
{
  UNUSED(grab_base);
  UNUSED(time_msec);
  UNUSED(source);
  UNUSED(orientation);
  UNUSED(delta);
  UNUSED(delta_discrete);
}

static void
zns_picture_ray_grab_frame(struct zn_ray_grab *grab_base)
{
  UNUSED(grab_base);
}

static void
zns_picture_ray_grab_rebase(struct zn_ray_grab *grab_base)
{
  UNUSED(grab_base);
}

static void
zns_picture_ray_grab_cancel(struct zn_ray_grab *grab_base)
{
  struct zns_picture_ray_grab *self = zn_container_of(grab_base, self, base);
  struct zn_shell *shell = zn_server_get_singleton()->shell;
  self->view->held = false;
  if (self->carried_msec != 0) zns_overview_lay_out(shell);
  wl_list_remove(&self->view_destroy_listener.link);
  free(self);
}

static const struct zn_ray_grab_interface implementation = {
    .motion_relative = zns_picture_ray_grab_motion_relative,
    .button = zns_picture_ray_grab_button,
    .axis = zns_picture_ray_grab_axis,
    .frame = zns_picture_ray_grab_frame,
    .rebase = zns_picture_ray_grab_rebase,
    .cancel = zns_picture_ray_grab_cancel,
};

static void
zns_picture_ray_grab_handle_view_destroy(
    struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zns_picture_ray_grab *self =
      zn_container_of(listener, self, view_destroy_listener);
  zn_ray_end_grab(self->base.ray);
}

void
zns_picture_ray_grab_start(struct zn_ray *ray, struct zns_view *view)
{
  struct zn_server *server = zn_server_get_singleton();
  if (server->input_manager->seat->pressing_button_count == 0) return;

  struct zns_picture_ray_grab *self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    return;
  }
  self->base.impl = &implementation;
  self->view = view;
  self->distance = ray->length;
  zn_ray_get_tip(ray, self->start_tip);
  self->view_destroy_listener.notify = zns_picture_ray_grab_handle_view_destroy;
  wl_signal_add(&view->events.destroy, &self->view_destroy_listener);
  zn_ray_start_grab(ray, &self->base);
}
