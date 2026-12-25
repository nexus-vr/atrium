#pragma once

#include <cairo.h>
#include <cglm/types.h>

#include "zen/appearance/system.h"

/**
 * A frame of glass without a window in it: the outline where a carried window
 * would go, or a workspace above the overview. Drawn like a window's own frame
 * (zna/view-frame.c).
 */
struct zna_frame;

/** Made just before it is shown: what is made later is drawn over it. */
struct zna_frame *zna_frame_create(struct zna_system *system);

/**
 * @param transform of its top-left corner: meters, x right, y up
 * @param density of its glass, 0 (none) to 1
 * @param bright its outline shows at a glance
 */
void zna_frame_show(struct zna_frame *self, mat4 transform, vec2 size,
    float density, bool bright);

/** What its glass shows, all over it. */
void zna_frame_set_picture(struct zna_frame *self, cairo_surface_t *picture);

/** The ray is on it: its glass is lighter. */
void zna_frame_set_hovered(struct zna_frame *self, bool hovered);

void zna_frame_destroy(struct zna_frame *self);
