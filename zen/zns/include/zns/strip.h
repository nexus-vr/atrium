#pragma once

#include <cglm/types.h>
#include <stdbool.h>
#include <stdint.h>

#include "desktop.h"

struct zn_shell;
struct zna_frame;
struct zns_node;
struct zns_overview_field;

/** How high it is, meters. */
#define ZNS_STRIP_HEIGHT 0.118f

/**
 * The workspaces, as a row of small frames above the overview: each with its
 * number and the icons of its apps. A click goes there; the picture of a
 * window dropped on one moves the window there.
 */
struct zns_strip {
  struct {
    struct zna_frame *frame;
    mat4 transform;  // of its top-left corner
    vec3 center;
    uint32_t drawn;  // what its picture shows (a hash)
  } frames[ZNS_WORKSPACE_MAX];
  int count;  // 0: not shown
  vec2 size;  // of one, meters
  int lit;    // the ray is on this one; -1: none
  int pressed;
  struct zns_node *node;  // nullable: made when it is first shown
};

/** Shows it with its lower edge at this height, or brings it up to date. */
void zns_strip_show(struct zn_shell *shell,
    const struct zns_overview_field *field, float bottom);

void zns_strip_hide(struct zn_shell *shell);

/** The workspace (from 0) whose frame this ray meets, and lights it; -1. */
int zns_strip_point(struct zn_shell *shell, vec3 origin, vec3 direction);

void zns_strip_fini(struct zn_shell *shell);
