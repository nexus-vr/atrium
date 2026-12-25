#pragma once

#include <stdbool.h>

#include "zen/view-frame.h"

struct zn_shell;

/** What a click on a window's bar does (action-...-titlebar). */
enum zns_title_action {
  ZNS_TITLE_NONE = 0,
  ZNS_TITLE_MAXIMIZE,
  ZNS_TITLE_MINIMIZE,
  ZNS_TITLE_LOWER,
  ZNS_TITLE_MENU,
};

/** What gives a window the keyboard (focus-mode). */
enum zns_focus_mode {
  ZNS_FOCUS_CLICK = 0,
  ZNS_FOCUS_SLOPPY,  // the ray on it
  ZNS_FOCUS_MOUSE,   // ... and off it again: none has it
};

/**
 * What the user chose in Settings about windows and workspaces. The desktop
 * service (shell/parts/windows.py) sends each key when it starts and when it
 * changes, as a control word: the key's own name and its value, as in
 * "num-workspaces 4"; without a value, as Ubuntu has it.
 */
struct zns_settings {
  enum zn_view_button buttons[3];  // button-layout, from left to right
  int double_click, middle_click, right_click;  // enum zns_title_action
  int window_key;         // held with a button on a window: Super, Alt or none
  int resize_with_right;  // that key and this button; else the middle one
  int focus_mode;         // enum zns_focus_mode
  int auto_raise, auto_raise_msec;
  int dynamic_workspaces, workspaces;  // as many as needed, or so many
  int windows_from_here, apps_from_here;  // Alt+Tab, Super+Tab: only this
                                          // workspace's
  int check_alive_msec;  // an app that says nothing for so long: 0 never asks
  int tiling_popup;      // what goes beside a window that was snapped?
  int tiling_from_all;   // ... from all workspaces
  int raise_tile_group;  // snapped windows come in front together
  int dock_fixed;        // the bar stays; else you see it when you look there
  int no_lock;           // whoever looks after this PC forbids locking by hand
  int animations;        // glides; else everything is in place at once
};

void zns_settings_init(struct zns_settings *self);

/** Takes a control line if it starts with the name of a key. */
bool zns_settings_run(struct zn_shell *shell, const char *line);
