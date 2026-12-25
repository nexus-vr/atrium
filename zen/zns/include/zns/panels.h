#pragma once

#include <stdbool.h>

struct zn_shell;
struct zns_view;

/** Where one of Atrium's own windows opens (the list is in panels.c). */
enum zns_panel_place {
  ZNS_PANEL_NONE = 0,  // an ordinary window
  ZNS_PANEL_FRONT,     // straight ahead, nearer than any window
  ZNS_PANEL_UNDER,     // below the window you type in; goes along with it
  ZNS_PANEL_GAZE,      // a little below the middle of your view; keeps up
  ZNS_PANEL_GAZE_LOW,  // ... and one below that
  ZNS_PANEL_BACK,      // on the wall behind all windows; nearer once no
                       // window is there
};

enum zns_panel_place zns_view_get_panel_place(struct zns_view *self);

/** One of Atrium's own windows or a question of the system. They are on every
 * workspace and never in the grid. */
bool zns_view_is_panel(struct zns_view *self);

/** Placed by where you look or type: never moved with the windows. */
bool zns_view_goes_with_you(struct zns_view *self);

/** False: it types into another window, or shows something over it. A click
 * on it leaves that one alone. */
bool zns_view_takes_keyboard(struct zns_view *self);

/** Frame and place of a new window that is a panel. */
void zns_panels_handle_new_view(struct zns_view *view);

/** Places a panel that goes under a window, near the gaze or at the back;
 * false if it is none of those. */
bool zns_panels_place(struct zn_shell *shell, struct zns_view *view);

/** They keep up with their window and the user. Called often. */
void zns_panels_follow(struct zn_shell *shell);
