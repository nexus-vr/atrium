#pragma once

#include <cglm/types.h>
#include <stdbool.h>

#include "desktop.h"

struct zn_shell;
struct zn_view_frame;
struct zns_view;

#define ZNS_OVERVIEW_MAX 24  // more windows than this: the oldest stay put

enum zns_overview_mode {
  ZNS_OVERVIEW_CLOSED = 0,
  // the bar, a controller, Super+S: this workspace's windows, and above them
  // the workspaces (zns/strip.h). Stays until one is picked, or it is
  // dismissed (Escape, clicking away, the same button again)
  ZNS_OVERVIEW_BROWSE,
  // open while Alt or Super is held (zns/switcher.h); letting go picks
  ZNS_OVERVIEW_WINDOWS,  // Alt+Tab: this workspace's, those put away too
  ZNS_OVERVIEW_APPS,     // Super+Tab: a stack for each app, of all workspaces
                         // (which ones: zns/settings.h)
  ZNS_OVERVIEW_GROUP,    // the key above Tab: the windows of the app in use
  // what goes beside a window that was just snapped? The others, on the part
  // of the wall that is left
  ZNS_OVERVIEW_BESIDE,
};

/** Where the pictures are laid out: on an arc around the user. */
struct zns_overview_field {
  vec3 head, forward;  // where the arc's middle is, from the user
  float distance;
  float middle;        // height of its middle
  float width, height;
};

/**
 * All windows at a glance: each glides to its place in a grid, shrunk to fit,
 * most recently used first. The one picked gets the keyboard, the others
 * return to exactly where they were. Meanwhile no app has the keyboard, and
 * apps don't notice the ray on their pictures.
 */
struct zns_overview {
  enum zns_overview_mode mode;
  struct zns_view *views[ZNS_OVERVIEW_MAX];  // cell by cell; an app's stack
                                             // from front to back
  int count;
  int cells, columns;
  int selected;  // the cell that Enter or letting go picks: it stands out
  bool stepped;  // an app's own windows were gone through
  struct zns_view *was_focused;  // nullable: it had the keyboard
  struct zns_overview_field field;
  enum zns_snap beside;  // the part of the wall to fill

  // the ray chooses too, but only once it has moved: a hand at rest on some
  // window doesn't take part in Alt+Tab
  vec3 ray_was;
  bool ray_moved;
};

/** Opens it; with nothing to show, only BROWSE opens. */
void zns_overview_open(struct zn_shell *shell, enum zns_overview_mode mode);

/** Every window back to where it was; `pick` (nullable) gets the keyboard,
 * else the one that had it. */
void zns_overview_close(struct zn_shell *shell, struct zns_view *pick);

bool zns_overview_is_open(struct zn_shell *shell);

/** The window that Enter would pick; NULL if there is none. */
struct zns_view *zns_overview_get_chosen(struct zn_shell *shell);

/** Chooses the next one to the side, or in the next row. */
void zns_overview_step(struct zn_shell *shell, int x, int y);

/** ... the next window of the chosen app (mode APPS). */
void zns_overview_step_within(struct zn_shell *shell, int step);

/** The ray is on this picture. */
void zns_overview_point(struct zn_shell *shell, struct zns_view *view);

/** Picks this window (or the window of this dialog). False if it isn't in
 * the overview. */
bool zns_overview_pick(struct zn_shell *shell, struct zns_view *view);

/** This window is about to get the keyboard in some other way: it is picked,
 * or the overview just closes. */
void zns_overview_make_way(struct zn_shell *shell, struct zns_view *view);

/** Windows came, went, or changed: the grid as it should be now. */
void zns_overview_refresh(struct zn_shell *shell);

/** Every picture (back) to its place, one that was carried too. */
void zns_overview_lay_out(struct zn_shell *shell);

/** Whether this window's picture is there, or that of a dialog's window. */
bool zns_overview_has(struct zns_view *view);

/** The windows a mode shows, in their order: used last comes first. */
int zns_overview_collect(struct zn_shell *shell, enum zns_overview_mode mode,
    struct zns_view *views[ZNS_OVERVIEW_MAX]);

/** What a picture's frame shows: title, icon, close button. */
void zns_overview_get_frame(
    struct zns_view *view, struct zn_view_frame *frame);

/** A window has opened. */
void zns_overview_handle_new_view(
    struct zn_shell *shell, struct zns_view *view);

/** A window is going away. */
void zns_overview_forget(struct zn_shell *shell, struct zns_view *view);
