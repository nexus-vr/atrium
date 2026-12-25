#pragma once

#include "zen/ray.h"
#include "zen/shell/shell.h"

struct zns_bounded;

struct zns_default_ray_grab {
  struct zn_ray_grab base;

  struct zn_shell *shell;  // nonnull, reference

  enum wlr_button_state button_state;
};

/** For every grab: moves the ray's origin, and turns it, by so much. */
void zns_ray_grab_move(
    struct zn_ray *ray, vec3 origin, float polar, float azimuthal);

/** Something came, went or moved under a ray that may be standing still. */
void zns_ray_grab_refresh(void);

/**
 * @return NULL if the grab is not zns_default_grab
 */
struct zns_default_ray_grab *zns_default_ray_grab_get(struct zn_ray_grab *grab);

void zns_default_ray_grab_init(
    struct zns_default_ray_grab *self, struct zn_shell *shell);

void zns_default_ray_grab_fini(struct zns_default_ray_grab *self);
