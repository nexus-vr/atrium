#pragma once

#include "zen/ray.h"

/**
 * Slides the top bar up and down while the ray holds its grip (its left
 * end): the bar's height follows the ray's tilt, along an arc around the
 * user's head (see zns_home::bar).
 */
struct zns_bar_move_ray_grab {
  struct zn_ray_grab base;
};

void zns_bar_move_ray_grab_start(struct zn_ray *ray);
