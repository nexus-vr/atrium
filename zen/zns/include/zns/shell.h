#pragma once

#include <zwnr/shell.h>

#include "alive.h"
#include "arrows.h"
#include "desktop.h"
#include "focus.h"
#include "home.h"
#include "shortcuts.h"
#include "tiling.h"
#include "overview.h"
#include "lock.h"
#include "node.h"
#include "pointer.h"
#include "settings.h"
#include "snap-ghost.h"
#include "strip.h"
#include "switcher.h"
#include "ray-grab/default.h"
#include "zen/shell/shell.h"

struct zns_bounded;
struct zns_seat_capsule;
struct zns_window_list;

struct zn_shell {
  struct zwnr_shell *zwnr_shell;

  struct zns_node *root;

  struct zns_node *ray_focus;

  struct zns_seat_capsule *seat_capsule;

  struct zns_default_ray_grab default_grab;

  struct wl_list view_list;  // zns_view::link, 2D windows floating in VR

  struct zns_home home;  // the launcher

  struct zns_window_list *window_list;  // nullable; open windows for the bar

  struct zns_tiling tiling;  // Hyprland-style tiling, off by default

  struct zns_overview overview;  // all windows at a glance
  struct zns_switcher switcher;  // ... by keyboard: Alt+Tab and the like
  struct zns_strip strip;        // ... and the workspaces above them

  struct zns_lock lock;  // the lock screen

  struct zns_desktop desktop;  // minimize, maximize and snap, workspaces

  struct zns_focus focus;  // who gets the keyboard
  struct zns_pointer pointer;
  struct wl_event_source *alive_timer;  // while an app is asked if it is there

  struct zns_snap_ghost snap_ghost;  // where a carried window would snap
  struct zns_arrows arrows;  // a window moved or resized by keyboard

  struct zns_shortcuts shortcuts;  // the ones chosen in Settings

  struct zns_settings settings;  // windows and workspaces, from Settings

  // Windows get placed in front of the user once the headset reports where
  // that is, shortly after entering VR.
  struct wl_event_source *place_views_timer;
  int place_views_attempts;

  // an app asking to bring a window forward (a link opening the browser)
  struct wlr_xdg_activation_v1 *xdg_activation;  // nullable
  // apps that can are told to leave the title bar to Zen's window frame
  struct wlr_xdg_decoration_manager_v1 *xdg_decoration_manager;  // nullable
  struct wlr_server_decoration_manager *server_decoration_manager;  // nullable

  struct wl_listener new_view_listener;
  struct wl_listener xdg_activation_request_listener;
  struct wl_listener new_toplevel_decoration_listener;
  struct wl_listener new_bounded_listener;
  struct wl_listener new_expansive_listener;
  struct wl_listener new_board_listener;
  struct wl_listener display_system_changed_listener;
  struct wl_listener ray_focus_node_destroy_listener;
};

/**
 * @param node is nonnull
 */
void zn_shell_ray_enter(
    struct zn_shell *self, struct zns_node *node, vec3 origin, vec3 direction);

void zn_shell_ray_clear_focus(struct zn_shell *self);
