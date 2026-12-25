#pragma once

#include <cglm/types.h>

#include "base-unit.h"
#include "zen/appearance/view.h"
#include "zen/renderer/virtual-object.h"

struct zna_view {
  struct zn_view *zn_view;  // nonnull
  struct zna_system *system;

  // null when the current session does not exist, not null otherwise
  struct znr_virtual_object *virtual_object;

  struct zna_base_unit *base_unit;

  // glass panel and window bar behind/under the window, VR only
  struct zna_base_unit *frame_unit;

  struct {
    int64_t msec, busy_msec, sent_bytes;
  } cable;  // as it was at the last zna_view_take_room

  struct wl_listener session_created_listener;
  struct wl_listener session_destroyed_listener;
};

/**
 * The window's transform while it fades in: scaled about its center from 94%
 * (geometry.transform's origin is the surface's top-left corner, y up).
 */
void zna_view_appear_transform(struct zn_view *view, mat4 out);
