#pragma once

#include "zen/appearance/system.h"

struct zna_view;
struct zn_view;

enum zna_view_damage_flag {
  ZNA_VIEW_DAMAGE_GEOMETRY = 1 << 0,
  ZNA_VIEW_DAMAGE_TEXTURE = 1 << 1,
};

/**
 * Sends to the headset what has changed.
 * @return what has to wait: the headset is still busy with the window's last
 * picture, or the window isn't shown
 */
uint32_t zna_view_commit(struct zna_view *self, uint32_t damage);

/**
 * How many times as large the window's pictures may be for the cable to carry
 * them as often as they came since this was asked last: less than 1 if they
 * are too much for it.
 */
float zna_view_take_room(struct zna_view *self);

/** @return how much larger the lens shows it: 1 if there is none on it */
float zna_view_get_lens(struct zna_view *self);

struct zna_view *zna_view_create(
    struct zn_view *zn_view, struct zna_system *system);

void zna_view_destroy(struct zna_view *self);
