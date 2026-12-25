#include "zen/appearance/look.h"

#include <cglm/mat4.h>
#include <math.h>
#include <wlr/types/wlr_seat.h>
#include <zen-common.h>

#include "system.h"
#include "zen/input/input-manager.h"
#include "zen/input/seat.h"
#include "zen/server.h"
#include "zen/view.h"

#define LENS_DEGREES 7.f     // from its middle to its edge
#define LENS_RADIUS_PX 150.f  // where that isn't known

static void
zna_look_update_colours(struct zna_system *system)
{
  struct zna_look *self = &system->look;
  mat4 night = GLM_MAT4_IDENTITY_INIT, filter = GLM_MAT4_IDENTITY_INIT;

  if (self->kelvin > 0) {
    // the colour of white at that warmth (Tanner Helland's fit)
    float t = self->kelvin / 100;
    night[1][1] = glm_clamp((99.47f * logf(t) - 161.12f) / 255, 0, 1);
    night[2][2] =
        t > 19 ? glm_clamp((138.52f * logf(t - 10) - 305.04f) / 255, 0, 1) : 0;
  }

  if (self->filter == ZNA_LOOK_GREY) {
    for (int i = 0; i < 3; i++) {
      filter[0][i] = 0.299f;
      filter[1][i] = 0.587f;
      filter[2][i] = 0.114f;
    }
  }

  if (self->kelvin > 0 || self->filter == ZNA_LOOK_GREY) {
    glm_mat4_mul(night, filter, self->colours);
  } else {
    glm_mat4_zero(self->colours);
  }
  wl_signal_emit(&system->events.look_changed, NULL);
}

void
zna_look_set_night(struct zna_system *system, float kelvin)
{
  system->look.kelvin = kelvin >= 1000 && kelvin < 6500 ? kelvin : 0;
  zna_look_update_colours(system);
}

void
zna_look_set_filter(struct zna_system *system, enum zna_look_filter filter)
{
  system->look.filter = filter;
  zna_look_update_colours(system);
}

void
zna_look_set_lens(struct zna_system *system, float factor)
{
  system->look.factor = factor > 1 ? fminf(factor, 10) : 0;
}

float
zna_look_get_lens(struct zna_system *system)
{
  return system->look.factor;
}

void
zna_look_move_lens(struct zna_system *system)
{
  struct zna_look *self = &system->look;
  if (self->factor == 0 && self->lens_surface == NULL) return;

  struct zn_server *server = zn_server_get_singleton();
  struct wlr_seat *seat = server->input_manager->seat->wlr_seat;
  // an app that takes no input isn't told where the pointer is, nor is this
  struct wlr_surface *surface =
      self->factor > 0 && seat->pointer_state.focused_client
          ? seat->pointer_state.focused_surface
          : NULL;
  vec4 lens = {seat->pointer_state.sx, seat->pointer_state.sy, LENS_RADIUS_PX,
      self->factor};
  while (surface && wlr_surface_is_subsurface(surface)) {
    struct wlr_subsurface *part = wlr_subsurface_from_wlr_surface(surface);
    lens[0] += part->current.x;
    lens[1] += part->current.y;
    surface = part->parent;
  }

  struct zn_view *view;
  wl_list_for_each (view, &server->scene->view_list, link) {
    float pixels = zn_view_get_pixels_per_degree(view);
    if (view->surface == surface && pixels > 0)
      lens[2] = roundf(LENS_DEGREES * pixels / 10) * 10;  // steady
  }

  if (surface == self->lens_surface && glm_vec4_eqv(lens, self->lens)) return;
  self->lens_surface = surface;
  glm_vec4_copy(lens, self->lens);
  wl_signal_emit(&system->events.look_changed, self->lens);
}
