#include "zns/ray-grab/bar-move.h"

#include <cglm/vec3.h>
#include <math.h>
#include <stdlib.h>
#include <zen-common.h>

#include "zen/appearance/ray.h"
#include "zen/input/input-manager.h"
#include "zen/input/seat.h"
#include "zen/server.h"
#include "zns/home.h"
#include "zns/shell.h"

static struct zns_home *
zns_bar_move_home(void)
{
  struct zn_server *server = zn_server_get_singleton();
  return &server->shell->home;
}

static void
zns_bar_move_ray_grab_motion_relative(struct zn_ray_grab *grab_base,
    vec3 origin, float polar, float azimuthal, uint32_t time_msec)
{
  UNUSED(time_msec);
  struct zn_ray *ray = grab_base->ray;

  zns_ray_grab_move(ray, origin, polar, azimuthal);

  zns_home_bar_drag(zns_bar_move_home(), ray->direction);
  zna_ray_commit(ray->appearance);
}

static void
zns_bar_move_ray_grab_button(struct zn_ray_grab *grab_base,
    uint32_t time_msec, uint32_t button, enum wlr_button_state state)
{
  UNUSED(time_msec);
  UNUSED(button);
  struct zn_server *server = zn_server_get_singleton();
  if (state == WLR_BUTTON_RELEASED &&
      server->input_manager->seat->pressing_button_count == 0) {
    zn_ray_end_grab(grab_base->ray);
  }
}

static void
zns_bar_move_ray_grab_axis(struct zn_ray_grab *grab_base, uint32_t time_msec,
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
zns_bar_move_ray_grab_frame(struct zn_ray_grab *grab_base)
{
  UNUSED(grab_base);
}

static void
zns_bar_move_ray_grab_rebase(struct zn_ray_grab *grab_base)
{
  UNUSED(grab_base);
}

static void
zns_bar_move_ray_grab_cancel(struct zn_ray_grab *grab_base)
{
  struct zns_bar_move_ray_grab *self = zn_container_of(grab_base, self, base);
  zns_home_bar_release(zns_bar_move_home());
  free(self);
}

static const struct zn_ray_grab_interface implementation = {
    .motion_relative = zns_bar_move_ray_grab_motion_relative,
    .button = zns_bar_move_ray_grab_button,
    .axis = zns_bar_move_ray_grab_axis,
    .frame = zns_bar_move_ray_grab_frame,
    .rebase = zns_bar_move_ray_grab_rebase,
    .cancel = zns_bar_move_ray_grab_cancel,
};

void
zns_bar_move_ray_grab_start(struct zn_ray *ray)
{
  struct zns_bar_move_ray_grab *self = zalloc(sizeof *self);
  if (self == NULL) return;
  self->base.impl = &implementation;
  zns_home_bar_drag_begin(zns_bar_move_home(), ray->direction);
  zn_ray_start_grab(ray, &self->base);
}
