#pragma once

#include "base-unit.h"
#include "zen/ray.h"

/** A picture at the end of the ray (struct zn_ray_picture), facing you. */
struct zna_ray_picture_unit {
  struct zna_base_unit *base_unit;
  bool shown;
};

/** How far in front of the end of the ray it floats, meters. */
float zna_ray_picture_get_lift(struct zn_ray *ray, struct zn_ray_picture *self);

/** The end of the ray, `lift` meters nearer to your eyes and facing them. */
void zna_ray_picture_get_place(struct zn_ray *ray, float lift, mat4 place);

void zna_ray_picture_unit_commit(struct zna_ray_picture_unit *self,
    struct zn_ray *ray, struct zn_ray_picture *picture);

void zna_ray_picture_unit_setup_renderer_objects(
    struct zna_ray_picture_unit *self, struct znr_dispatcher *dispatcher,
    struct znr_virtual_object *virtual_object);

void zna_ray_picture_unit_teardown_renderer_objects(
    struct zna_ray_picture_unit *self);

struct zna_ray_picture_unit *zna_ray_picture_unit_create(
    struct zna_system *system);

void zna_ray_picture_unit_destroy(struct zna_ray_picture_unit *self);
