#pragma once

#include "view.h"

/**
 * The frame around a window in VR: the outline, the bar and its buttons. The
 * sizes come from zn_view_get_floating_layout (zen/view-frame.c).
 */
struct zna_base_unit *zna_view_frame_create_unit(struct zna_system *system);

/** Sends the frame's current place and highlights to the headset. */
void zna_view_frame_commit(struct zna_view *self);
