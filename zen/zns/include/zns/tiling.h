#pragma once

#include <cglm/types.h>
#include <stdbool.h>
#include <wayland-server-core.h>

struct zn_shell;
struct zns_view;

#define ZNS_TILE_MAX 12  // more windows than this stay where they are

struct zns_tile {
  float x, y, w, h;  // meters on the unrolled wall, from its top-left, y down
};

/** Each window's share of the grid, kept while its workspace isn't shown. */
struct zns_tiling_shares {
  int count;
  struct zns_view *members[ZNS_TILE_MAX];
  float width;
  float ratio[ZNS_TILE_MAX];
  bool across[ZNS_TILE_MAX];
};

/** A curved wall in front of the user that windows are laid out on. */
struct zns_tiling_wall {
  float head[3], forward[3];
  float width, height;
};

/**
 * Hyprland-style "dwindle" tiling, bent around the user: the windows share a
 * curved wall in front of them. Each window splits off its share of the
 * space left (side by side or one above the other, whichever gives it a
 * better shape); every window starts with an equal share, and the wall
 * widens around the user as more windows open, so none gets tiny.
 *
 * In the grid, resizing a window moves the edge it shares with its
 * neighbours, so they make room (or take it). Dragging a window out of the
 * grid frees it; the others close the gap. Windows glide to their new tiles.
 * Turning tiling on from the bar or Super+T puts every window back in the
 * grid; "tile on keep" (what the AI uses) leaves out the ones the user took
 * out. Agent panels (Atrium's and the others') are never in the grid.
 *
 * When windows come and go the others keep their share of the wall: a new
 * one takes 1/n and everyone else gives up a little in proportion, so sizes
 * the user set in the grid survive a window opening or closing.
 *
 * Toggle with Super+T, the top bar's tile button, or "tile toggle" written
 * to the control FIFO (see window-list.h).
 */
struct zns_tiling {
  bool enabled;
  float head[3];     // where the wall is centered, fixed while tiling is on
  float forward[3];  // the direction the wall faces from, flat
  struct wl_event_source *idle;  // a pending retile

  int count;                   // windows the shares below are for
  struct zns_view *members[ZNS_TILE_MAX];  // ...and which (only compared)
  float width;                 // the wall's width for them, meters
  float ratio[ZNS_TILE_MAX];   // each split: the share its window takes
  bool across[ZNS_TILE_MAX];   // each split: one above the other (else side by side)

  struct {                     // a window being resized in the grid
    struct zns_view *view;     // NULL when none
    int index;
    float ratio[ZNS_TILE_MAX];
    struct zns_tile tiles[ZNS_TILE_MAX], spaces[ZNS_TILE_MAX];
  } resize;
};

void zns_tiling_toggle(struct zn_shell *shell);

/**
 * Turns the grid on or off. gather: every window goes in (the bar, Super+T);
 * otherwise windows the user took out of the grid stay out.
 */
void zns_tiling_set_enabled(struct zn_shell *shell, bool on, bool gather);

/** Takes a window out of the grid (true) or lets it back in (false). */
void zns_tiling_set_untiled(
    struct zn_shell *shell, struct zns_view *view, bool untiled);

/** The window is going away: forget it (no stale pointers kept). */
void zns_tiling_forget(struct zn_shell *shell, struct zns_view *view);

/** Lays the windows out again soon (after this event), gliding. */
void zns_tiling_schedule(struct zn_shell *shell);

bool zns_tiling_is_enabled(struct zn_shell *shell);

/** The window is in the grid. */
bool zns_tiling_has(struct zn_shell *shell, struct zns_view *view);

/** Takes the window out of the grid (dragged away); the others close up. */
void zns_tiling_pull_out(struct zn_shell *shell, struct zns_view *view);

/** A resize drag of a window in the grid begins; false if it isn't in it. */
bool zns_tiling_resize_begin(struct zn_shell *shell, struct zns_view *view);

/**
 * The dragged edges (enum wlr_edges) have moved dx, dy meters (right, down)
 * from where they were: the window's neighbours make room.
 */
void zns_tiling_resize_update(
    struct zn_shell *shell, uint32_t edges, float dx, float dy);

void zns_tiling_resize_end(struct zn_shell *shell);

void zns_tiling_save_shares(
    struct zns_tiling *self, struct zns_tiling_shares *out);

void zns_tiling_load_shares(
    struct zns_tiling *self, const struct zns_tiling_shares *in);

/** Where a window filling this part of a wall has its top-left corner, which
 * way it faces, and its width and height in meters. */
void zns_tiling_get_spot(const struct zns_tiling_wall *wall,
    const struct zns_tile *tile, vec3 corner, versor rotation, vec2 size);

/** Moves and sizes a window to fill such a spot. `share`: its distance as a
 * share of the wall's; a nearer window is drawn finer, so it looks the same. */
void zns_tiling_fill_spot(struct zn_shell *shell, struct zns_view *view,
    vec3 corner, versor rotation, vec2 size, float share, bool glide);

void zns_tiling_fini(struct zns_tiling *self);
