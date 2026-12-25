#include <stdlib.h>
#include <string.h>
#include <zen-common.h>

#include "zen/appearance/look.h"
#include "zen/bell.h"
#include "zen/frame-export.h"
#include "zen/server.h"
#include "zen/toplevel-drag.h"
#include "zns/home.h"
#include "zns/shell.h"
#include "zns/tiling.h"
#include "zns/verbs.h"
#include "zns/view.h"
#include "zns/window-list.h"

struct zn_view *
zn_frame_export_find_view(unsigned long id)
{
  struct zns_view *view = zns_window_list_find(id);
  return view ? view->zn_view : NULL;
}

void
zn_toplevel_drag_hold(struct zn_view *zn_view)
{
  struct zn_shell *shell = zn_server_get_singleton()->shell;
  struct zns_view *view;
  wl_list_for_each (view, &shell->view_list, link) {
    if (view->zn_view != zn_view) continue;
    if (view->snap.where == ZNS_SNAP_MAXIMIZED)
      zn_view->impl->set_maximized(zn_view, false);
    view->snap.where = ZNS_SNAP_NONE;
    zns_home_release_view(view);
    if (zns_tiling_has(shell, view)) zns_tiling_pull_out(shell, view);
  }
}

/** night KELVIN|off: warmer colours, less than 6500 */
static void
zns_verbs_night(struct zn_shell *shell, const char *arguments)
{
  UNUSED(shell);
  zna_look_set_night(
      zn_server_get_singleton()->appearance_system, strtof(arguments, NULL));
}

/** filter contrast|grey|off */
static void
zns_verbs_filter(struct zn_shell *shell, const char *arguments)
{
  UNUSED(shell);
  enum zna_look_filter filter = ZNA_LOOK_PLAIN;
  if (strncmp(arguments, "contrast", 8) == 0) filter = ZNA_LOOK_CONTRAST;
  if (strncmp(arguments, "grey", 4) == 0) filter = ZNA_LOOK_GREY;
  zna_look_set_filter(zn_server_get_singleton()->appearance_system, filter);
}

/** lens [FACTOR|off]: the magnifier at the ray; without either on or off */
static void
zns_verbs_lens(struct zn_shell *shell, const char *arguments)
{
  UNUSED(shell);
  static float last = 2;
  struct zna_system *system = zn_server_get_singleton()->appearance_system;
  float factor = strtof(arguments, NULL);
  if (*arguments == '\0' && zna_look_get_lens(system) == 0) factor = last;
  if (factor > 1) last = factor;
  zna_look_set_lens(system, factor);
}

/** flash ID: the window lights up for a moment */
static void
zns_verbs_flash(struct zn_shell *shell, const char *arguments)
{
  UNUSED(shell);
  struct zns_view *view = zns_window_list_find(strtoul(arguments, NULL, 10));
  if (view) zn_view_flash(view->zn_view);
}

/** visual-bell true|false: the window whose bell rings lights up */
static void
zns_verbs_visual_bell(struct zn_shell *shell, const char *arguments)
{
  UNUSED(shell);
  zn_bell_set_visual(strncmp(arguments, "true", 4) == 0);
}

/** Control words about the picture: night light, filters, the magnifier, the
 * bell one sees. */
const struct zns_verb zns_verbs_picture[] = {
    {"night", zns_verbs_night, true},
    {"filter", zns_verbs_filter, true},
    {"lens", zns_verbs_lens, true},
    {"flash", zns_verbs_flash, false},
    {"visual-bell", zns_verbs_visual_bell, true},
    {0},
};
