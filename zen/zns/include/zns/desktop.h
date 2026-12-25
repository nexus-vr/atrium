#pragma once

#include <cglm/types.h>
#include <stdbool.h>
#include <wayland-server-core.h>

#include "tiling.h"

struct zn_shell;
struct zn_view;
struct zns_view;

#define ZNS_WORKSPACE_MAX 12

/** Where on the wall in front of the user a window snaps to. */
enum zns_snap {
  ZNS_SNAP_NONE = 0,
  ZNS_SNAP_LEFT,
  ZNS_SNAP_RIGHT,
  ZNS_SNAP_TOP,
  ZNS_SNAP_BOTTOM,
  ZNS_SNAP_TOP_LEFT,
  ZNS_SNAP_TOP_RIGHT,
  ZNS_SNAP_BOTTOM_LEFT,
  ZNS_SNAP_BOTTOM_RIGHT,
  ZNS_SNAP_MAXIMIZED,
  ZNS_SNAP_COUNT,
};
/** What the control words call them. */
extern const char *const zns_snap_names[ZNS_SNAP_COUNT];

/**
 * What GNOME does with windows, in space:
 *
 * - minimized: the window leaves the room (its app keeps running) until it is
 *   focused again (the bar, Alt+Tab, a link that opens in it).
 * - maximized and half/quarter snapping: a flat screen's edges become a curved
 *   wall 1.5 m in front of the user. Restoring puts the window back exactly
 *   where it was, at its old size (and back in the grid, if it was there).
 *   Other windows stay where the user put them, mostly nearer than the wall:
 *   a window on it comes nearer than those it overlaps when it was used last,
 *   and goes back when one of them is used. It looks the same size meanwhile.
 * - workspaces: rooms of windows, one shown at a time; there is always an
 *   empty one after the last used. The bar, the agents' orbs and windows
 *   "on all workspaces" come along. Each keeps its own grid proportions.
 */
struct zns_desktop {
  int current;                               // the workspace shown, from 0
  struct zns_tiling_shares saved[ZNS_WORKSPACE_MAX];  // each one's grid

  bool has_wall;  // the snapping wall, kept while the user faces it
  vec3 wall_head;
  vec3 wall_forward;
  vec2 split;  // where its halves meet, as a share of its width and height

  int64_t clicked_msec;  // when the ray's button was last pressed

  struct wl_event_source *focus_idle;  // pending: focus the next window
  struct zn_view *fell_to;  // got the keyboard by itself (only compared)...
  int64_t fell_msec;        // ... then
};

void zns_desktop_fini(struct zn_shell *shell);

void zns_desktop_set_minimized(
    struct zn_shell *shell, struct zns_view *view, bool minimized);

/** NONE restores the window. */
void zns_desktop_snap(
    struct zn_shell *shell, struct zns_view *view, enum zns_snap where);

/** A window that was maximized on the monitor comes into the room: it fills
 * the wall, and goes back to the size it had before that. */
void zns_desktop_adopt_maximized(struct zn_shell *shell, struct zns_view *view);

/** The user has just snapped this window: if one part of the wall is left, the
 * other windows offer themselves for it (enable-tiling-popup). */
void zns_desktop_offer_rest(struct zn_shell *shell, struct zns_view *view);

/** The wall comes along with the user, unless one on it is still faced. */
void zns_desktop_update_wall(struct zn_shell *shell);

/** Where a window snapped there would be now: its top-left corner, which way
 * it faces, its size in meters. Its distance, as a share of the wall's. */
float zns_desktop_get_spot(struct zn_shell *shell, struct zns_view *view,
    enum zns_snap where, vec3 corner, versor rotation, vec2 size);

/** The edges (enum wlr_edges) of a snapped window where the wall is divided:
 * dragged, they move for its neighbours too. */
uint32_t zns_desktop_get_inner_edges(struct zns_view *view);

void zns_desktop_get_wall_size(vec2 size);  // meters

/** Divides the wall there: the windows on it get their new sizes. */
void zns_desktop_divide_wall(struct zn_shell *shell, vec2 split);

/** The distance of a snapped window, as a share of the wall's. */
float zns_desktop_get_share(struct zns_view *view);

/** The parts of the wall that no window (but `except`) takes, each as big as
 * can be, and how many. None while there is no window on the wall. */
int zns_desktop_find_free(
    struct zn_shell *shell, struct zns_view *except, enum zns_snap free[4]);

/** Where a window that isn't snapped goes back to: here, this size. */
void zns_desktop_note_rest(struct zn_shell *shell, struct zns_view *view);

/** It is no longer snapped; where it is and how big is up to the caller. */
void zns_desktop_take_off(struct zns_view *view);

/** ... it gets the size back that it had before. */
void zns_desktop_pull_off(struct zns_view *view);

/** The window used last comes in front of those that cover it, or stands
 * behind windows that are kept above: one on the wall looks as big as before,
 * any other comes nearer, and goes back to its own place when another one is
 * used. Called often; `now`: also right after a click. */
void zns_desktop_restack(struct zn_shell *shell, bool now);

/** In front of the windows it overlaps, or behind them: a little nearer or
 * farther along the line of sight. Lowered, it counts as used least. */
void zns_desktop_raise(struct zn_shell *shell, struct zns_view *view);
void zns_desktop_lower(struct zn_shell *shell, struct zns_view *view);

/** "Always on top": in front of the windows it overlaps, also when those are
 * used. */
void zns_desktop_set_above(
    struct zn_shell *shell, struct zns_view *view, bool above);

/** How many workspaces there are: the used ones and an empty one, or a fixed
 * number (dynamic-workspaces, num-workspaces). */
int zns_desktop_workspace_count(struct zn_shell *shell);

/** An empty one between others goes, unless the user is there; of a fixed
 * number, windows beyond it come to the last. Called often. */
void zns_desktop_tidy_workspaces(struct zn_shell *shell);

/** focus: the window used last there gets the keyboard. */
void zns_desktop_switch_workspace(
    struct zn_shell *shell, int workspace, bool focus);

/** Moves a window to another workspace; follow: the user goes with it. */
void zns_desktop_move_to_workspace(struct zn_shell *shell,
    struct zns_view *view, int workspace, bool follow);

void zns_desktop_set_sticky(
    struct zn_shell *shell, struct zns_view *view, bool sticky);

/** The window with the keyboard was used last (zns_view::focused_at) and comes
 * in front (raised_at). Called often, and before the order counts. */
void zns_desktop_note_used(struct zn_shell *shell);

/** The keyboard goes to the app window used last (not `except`), or to none
 * while the overview has it. */
void zns_desktop_focus_next(struct zn_shell *shell, struct zns_view *except);

/** NULL for a view that isn't in the shell (yet). */
struct zns_view *zns_desktop_find(
    struct zn_shell *shell, struct zn_view *zn_view);

/** An ordinary app window (not the bar, an agent's orb, the lock...). */
bool zns_desktop_is_app(struct zns_view *view);

/** The keyboard only just fell to the focused window. Windows often go and
 * come back in a row (Show desktop): those in between don't count as used. */
bool zns_desktop_is_passing(struct zn_shell *shell);

/** The focused window closed, or one came back: if no window has the
 * keyboard, the one used last gets it. */
void zns_desktop_schedule_focus_next(struct zn_shell *shell);

/** The view is going away: no stale pointers kept. */
void zns_desktop_forget(struct zn_shell *shell, struct zns_view *view);
