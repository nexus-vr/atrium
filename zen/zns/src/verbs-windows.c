#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "zen-common.h"
#include "zen/scene.h"
#include "zen/server.h"
#include "zns/ray-grab/picture.h"
#include "zns/ray-grab/view-move.h"
#include "zns/shell.h"
#include "zns/verbs.h"
#include "zns/view.h"
#include "zns/window-list.h"

/** dialog-of ID PARENT: float it in front of that window (0: none) */
static void
zns_verbs_dialog_of(struct zn_shell *shell, const char *arguments)
{
  unsigned long id = 0, parent = 0;
  sscanf(arguments, "%lu %lu", &id, &parent);
  struct zns_view *view = zns_window_list_find(id);
  if (view) zns_dialogs_set_window(view, zns_window_list_find(parent));
  zns_dialogs_follow(shell);
}

/** raise ID, lower ID: in front of what it overlaps, or behind */
static void
zns_verbs_raise(struct zn_shell *shell, const char *arguments)
{
  struct zns_view *view = zns_window_list_find(strtoul(arguments, NULL, 10));
  if (view) zns_desktop_raise(shell, view);
}

static void
zns_verbs_lower(struct zn_shell *shell, const char *arguments)
{
  struct zns_view *view = zns_window_list_find(strtoul(arguments, NULL, 10));
  if (view) zns_desktop_lower(shell, view);
}

/** above ID [0|1|-1]: keep it in front of the others (-1: switch) */
static void
zns_verbs_above(struct zn_shell *shell, const char *arguments)
{
  unsigned long id = 0;
  int above = 1;
  sscanf(arguments, "%lu %d", &id, &above);
  struct zns_view *view = zns_window_list_find(id);
  if (view == NULL) return;
  view = zns_view_get_root(view);
  zns_desktop_set_above(shell, view, above < 0 ? !view->above : above != 0);
}

/** attention ID [0|1]: it waits for the user, until they use it */
static void
zns_verbs_attention(struct zn_shell *shell, const char *arguments)
{
  unsigned long id = 0;
  int on = 1;
  sscanf(arguments, "%lu %d", &id, &on);
  struct zns_view *view = zns_window_list_find(id);
  if (view) zn_shell_set_attention(shell, view->zn_view, on != 0);
}

/** carry: the window under the ray goes along with it until the trigger is
 * let go (grip and trigger, Super and a press) */
static void
zns_verbs_carry(struct zn_shell *shell, const char *arguments)
{
  UNUSED(arguments);
  struct zn_scene *scene = zn_server_get_singleton()->scene;
  struct zns_node *node = shell->ray_focus;
  if (node == NULL || node->type != ZNS_NODE_VIEW) return;
  struct zns_view *view = node->user_data;
  if (zns_overview_has(view)) {
    zns_picture_ray_grab_start(scene->ray, zns_view_get_root(view));
    return;
  }
  if (view->is_bar || view->is_launcher || view->zn_view->floating.locked)
    return;
  zns_arrows_end(shell, true);
  zn_scene_set_focused_view(scene, view->zn_view);
  zns_view_move_ray_grab_start(scene->ray, view);
}

/** move-mode ID, resize-mode ID: by the arrow keys or the stick from now on;
 * Enter or the trigger keeps it, Escape undoes it */
static void
zns_verbs_move_mode(struct zn_shell *shell, const char *arguments)
{
  struct zns_view *view = zns_window_list_find(strtoul(arguments, NULL, 10));
  if (view) zns_arrows_start(shell, view, false);
}

static void
zns_verbs_resize_mode(struct zn_shell *shell, const char *arguments)
{
  struct zns_view *view = zns_window_list_find(strtoul(arguments, NULL, 10));
  if (view) zns_arrows_start(shell, view, true);
}

/** aside ID left|right|up|down: one place on, by its own width or height */
static void
zns_verbs_aside(struct zn_shell *shell, const char *arguments)
{
  unsigned long id = 0;
  char way[8] = "";
  sscanf(arguments, "%lu %7s", &id, way);
  struct zns_view *view = zns_window_list_find(id);
  int x = (strcmp(way, "right") == 0) - (strcmp(way, "left") == 0);
  int y = (strcmp(way, "up") == 0) - (strcmp(way, "down") == 0);
  if (view && (x || y)) zns_arrows_step_aside(shell, view, x, y);
}

/** switch last: to the window used before this one */
static void
zns_verbs_switch(struct zn_shell *shell, const char *arguments)
{
  if (strncmp(arguments, "last", 4) == 0) zns_switcher_go_back(shell);
}

/** Control words about windows: raise, lower, keep above, move, switch. */
const struct zns_verb zns_verbs_windows[] = {
    {"above", zns_verbs_above, false},
    {"aside", zns_verbs_aside, false},
    {"attention", zns_verbs_attention, false},
    {"carry", zns_verbs_carry, false},
    {"dialog-of", zns_verbs_dialog_of, false},
    {"lower", zns_verbs_lower, false},
    {"move-mode", zns_verbs_move_mode, false},
    {"raise", zns_verbs_raise, false},
    {"resize-mode", zns_verbs_resize_mode, false},
    {"switch", zns_verbs_switch, false},
    {0},
};
