#pragma once

struct zna_system;

/**
 * How everything looks to the user: night light, filters and the magnifier.
 * It is done while drawing: apps and the pictures of their windows are as they
 * were.
 */

/** @param kelvin how warm: 2700 like a lamp; 0 or 6500 and more: as it is */
void zna_look_set_night(struct zna_system *system, float kelvin);

enum zna_look_filter {
  ZNA_LOOK_PLAIN = 0,
  ZNA_LOOK_CONTRAST,
  ZNA_LOOK_GREY,
};

void zna_look_set_filter(
    struct zna_system *system, enum zna_look_filter filter);

/**
 * A round lens in windows, wherever the ray is.
 * @param factor how much larger it shows things; 1 or less: no lens
 */
void zna_look_set_lens(struct zna_system *system, float factor);

/** @return 0 if there is none */
float zna_look_get_lens(struct zna_system *system);
