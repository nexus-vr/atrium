#include "zns/snap-ghost.h"

#include <cglm/affine.h>
#include <cglm/quat.h>
#include <cglm/vec3.h>

#include "zen/appearance/frame.h"
#include "zen/server.h"
#include "zns/shell.h"
#include "zns/view.h"

#define NEAR_ANGLE (10.f * GLM_PIf / 180.f)  // as seen by the user
#define GLASS_DENSITY 0.35f

/** The middle of what has its top-left corner there. */
static void
zns_snap_ghost_get_center(
    vec3 corner, versor rotation, vec2 size, vec3 center)
{
  glm_quat_rotatev(
      rotation, (vec3){size[0] / 2.f, -size[1] / 2.f, 0}, center);
  glm_vec3_add(corner, center, center);
}

void
zns_snap_ghost_show(
    struct zn_shell *shell, struct zns_view *view, enum zns_snap where)
{
  struct zns_snap_ghost *self = &shell->snap_ghost;
  if (self->where == where) return;
  if (self->where == ZNS_SNAP_NONE) zns_desktop_update_wall(shell);
  self->where = where;
  if (where == ZNS_SNAP_NONE) {
    if (self->frame) zna_frame_destroy(self->frame);
    self->frame = NULL;
    return;
  }

  vec3 corner;
  versor rotation;
  mat4 transform;
  zns_desktop_get_spot(shell, view, where, corner, rotation, self->size);
  zns_snap_ghost_get_center(corner, rotation, self->size, self->center);
  glm_translate_make(transform, corner);
  glm_quat_rotate(transform, rotation, transform);
  if (self->frame == NULL)
    self->frame =
        zna_frame_create(zn_server_get_singleton()->appearance_system);
  if (self->frame)
    zna_frame_show(self->frame, transform, self->size, GLASS_DENSITY, true);
}

enum zns_snap
zns_snap_ghost_find_near(struct zn_shell *shell, struct zns_view *view)
{
  enum zns_snap free[4], near = ZNS_SNAP_NONE;
  float nearest = NEAR_ANGLE;
  int count = zns_desktop_find_free(shell, view, free);
  vec3 to_view;
  glm_vec3_sub(
      view->zn_view->floating.center, shell->desktop.wall_head, to_view);
  for (int i = 0; i < count; i++) {
    vec3 corner, center;
    versor rotation;
    vec2 size;
    zns_desktop_get_spot(shell, view, free[i], corner, rotation, size);
    zns_snap_ghost_get_center(corner, rotation, size, center);
    glm_vec3_sub(center, shell->desktop.wall_head, center);
    float angle = glm_vec3_angle(center, to_view);
    if (angle >= nearest) continue;
    nearest = angle;
    near = free[i];
  }
  return near;
}
