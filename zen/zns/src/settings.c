#include "zns/settings.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <zen-common.h>

#include "zns/shell.h"

static const char *const actions[] = {
    [ZNS_TITLE_NONE] = "none",
    [ZNS_TITLE_MAXIMIZE] = "toggle-maximize",
    [ZNS_TITLE_MINIMIZE] = "minimize",
    [ZNS_TITLE_LOWER] = "lower",
    [ZNS_TITLE_MENU] = "menu",
    NULL,
};

static const char *const switches[] = {"false", "true", NULL};
static const char *const window_keys[] = {"", "<Super>", "<Alt>", NULL};
static const char *const focus_modes[] = {"click", "sloppy", "mouse", NULL};

static const struct {
  const char *key;
  size_t offset;             // of an int in struct zns_settings
  const char *const *words;  // its values from 0 on; NULL: a number
} settings[] = {
    {"action-double-click-titlebar",
        offsetof(struct zns_settings, double_click), actions},
    {"action-middle-click-titlebar",
        offsetof(struct zns_settings, middle_click), actions},
    {"action-right-click-titlebar",
        offsetof(struct zns_settings, right_click), actions},
    {"mouse-button-modifier",
        offsetof(struct zns_settings, window_key), window_keys},
    {"resize-with-right-button",
        offsetof(struct zns_settings, resize_with_right), switches},
    {"focus-mode", offsetof(struct zns_settings, focus_mode), focus_modes},
    {"auto-raise", offsetof(struct zns_settings, auto_raise), switches},
    {"auto-raise-delay", offsetof(struct zns_settings, auto_raise_msec), NULL},
    {"dynamic-workspaces",
        offsetof(struct zns_settings, dynamic_workspaces), switches},
    {"num-workspaces", offsetof(struct zns_settings, workspaces), NULL},
    {"window-switcher-current-workspace-only",
        offsetof(struct zns_settings, windows_from_here), switches},
    {"app-switcher-current-workspace-only",
        offsetof(struct zns_settings, apps_from_here), switches},
    {"check-alive-timeout",
        offsetof(struct zns_settings, check_alive_msec), NULL},
    {"enable-tiling-popup",
        offsetof(struct zns_settings, tiling_popup), switches},
    {"tiling-popup-all-workspace",
        offsetof(struct zns_settings, tiling_from_all), switches},
    {"enable-raise-tile-group",
        offsetof(struct zns_settings, raise_tile_group), switches},
    {"dock-fixed", offsetof(struct zns_settings, dock_fixed), switches},
    {"disable-lock-screen", offsetof(struct zns_settings, no_lock), switches},
    {"animations", offsetof(struct zns_settings, animations), NULL},
};

/** button-layout: "close,minimize:maximize", from left to right. */
static void
zns_settings_set_buttons(struct zns_settings *self, const char *layout)
{
  static const char *const names[] = {
      [ZN_VIEW_BUTTON_MINIMIZE] = "minimize",
      [ZN_VIEW_BUTTON_MAXIMIZE] = "maximize",
      [ZN_VIEW_BUTTON_CLOSE] = "close",
  };
  int count = 0;
  memset(self->buttons, 0, sizeof self->buttons);
  while (*layout && count < 3) {
    size_t length = strcspn(layout, ":, '\n");
    for (int i = ZN_VIEW_BUTTON_MINIMIZE; i <= ZN_VIEW_BUTTON_CLOSE; i++) {
      if (strlen(names[i]) == length && strncmp(layout, names[i], length) == 0)
        self->buttons[count++] = i;
    }
    layout += length + (layout[length] != '\0');
  }
}

bool
zns_settings_run(struct zn_shell *shell, const char *line)
{
  struct zns_settings *self = &shell->settings;
  size_t length = strcspn(line, " \n");
  const char *value = line + length + strspn(line + length, " \n");
  bool chosen = *value != '\0';
  value += strspn(value, "'");
  struct zns_settings usual;
  zns_settings_init(&usual);
  if (strncmp(line, "button-layout", length) == 0 && length == 13) {
    if (chosen)
      zns_settings_set_buttons(self, value);
    else
      memcpy(self->buttons, usual.buttons, sizeof usual.buttons);
    return true;
  }
  for (size_t i = 0; i < sizeof settings / sizeof settings[0]; i++) {
    if (strlen(settings[i].key) != length ||
        strncmp(line, settings[i].key, length) != 0)
      continue;
    int *setting = (int *)((char *)self + settings[i].offset);
    *setting = chosen ? atoi(value)
                      : *(int *)((char *)&usual + settings[i].offset);
    for (int j = 0; chosen && settings[i].words && settings[i].words[j]; j++) {
      // "toggle-maximize-vertically" too: a window here has no such halves
      if (strncmp(value, settings[i].words[j], strlen(settings[i].words[j])) ==
          0)
        *setting = j;
    }
    self->workspaces = glm_clamp(self->workspaces, 1, ZNS_WORKSPACE_MAX);
    return true;
  }
  return false;
}

/** As Ubuntu has them. */
void
zns_settings_init(struct zns_settings *self)
{
  memset(self, 0, sizeof *self);
  zns_settings_set_buttons(self, ":minimize,maximize,close");
  self->double_click = ZNS_TITLE_MAXIMIZE;
  self->middle_click = ZNS_TITLE_LOWER;
  self->right_click = ZNS_TITLE_MENU;
  self->window_key = 1;
  self->auto_raise_msec = 500;
  self->dynamic_workspaces = true;
  self->workspaces = 4;
  self->windows_from_here = true;
  self->check_alive_msec = 5000;
  self->tiling_popup = true;
  self->raise_tile_group = true;
  self->dock_fixed = true;
  self->animations = true;
}
