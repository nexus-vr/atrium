#include "zns/shortcuts.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zen-common.h>

#include "zen/hook.h"
#include "zen/input/binding.h"
#include "zen/input/input-manager.h"
#include "zen/server.h"
#include "zns/shell.h"

#define REPEAT_DELAY_MS 450
#define REPEAT_INTERVAL_MS 90

struct zns_shortcut {
  struct zn_shell *shell;
  struct zn_binding *binding;
  bool repeat, tells_release;
  char *command;
  struct wl_list link;
};

static void
zns_shortcut_run(struct zns_shortcut *self)
{
  if (self->command[0] == '!') {
    zn_hook_run("shortcut", self->command + 1);
  } else {
    zn_shell_command(self->shell, self->command);
  }
}

static void
zns_shortcut_handle_key(uint32_t time_msec, uint32_t key, void *data)
{
  UNUSED(time_msec);
  struct zns_shortcut *self = data;
  struct zns_shortcuts *all = &self->shell->shortcuts;
  zns_focus_note_command(self->shell);
  zns_arrows_end(self->shell, true);
  if (zns_switcher_take_shortcut(self->shell, key)) return;
  if (self->repeat && all->repeat_timer) {
    all->repeating = self;
    wl_event_source_timer_update(all->repeat_timer, REPEAT_DELAY_MS);
  }
  if (self->tells_release) {
    all->held = self;
    all->held_key = key;
  }
  zns_shortcut_run(self);
}

static void
zns_shortcuts_let_go(struct zns_shortcuts *self)
{
  if (self->held == NULL) return;
  char word[512];
  snprintf(word, sizeof word, "%s:up", self->held->command + 1);
  self->held = NULL;
  zn_hook_run("shortcut", word);
}

static int
zns_shortcuts_handle_repeat(void *data)
{
  struct zns_shortcuts *self = data;
  if (self->repeating == NULL) return 0;
  if (zn_server_get_singleton()->screen_locked) {
    self->repeating = NULL;
    return 0;
  }
  zns_shortcut_run(self->repeating);
  wl_event_source_timer_update(self->repeat_timer, REPEAT_INTERVAL_MS);
  return 0;
}

static void
zns_shortcuts_handle_key_released(struct wl_listener *listener, void *data)
{
  uint32_t *key = data;
  struct zns_shortcuts *self =
      zn_container_of(listener, self, key_released_listener);
  self->repeating = NULL;
  if (*key == self->held_key) zns_shortcuts_let_go(self);
}

static void
zns_shortcuts_clear(struct zns_shortcuts *self)
{
  struct zns_shortcut *shortcut, *tmp;
  self->repeating = NULL;
  zns_shortcuts_let_go(self);
  wl_list_for_each_safe (shortcut, tmp, &self->list, link) {
    wl_list_remove(&shortcut->link);
    zn_binding_destroy(shortcut->binding);
    free(shortcut->command);
    free(shortcut);
  }
}

void
zns_shortcuts_reload(struct zn_shell *shell)
{
  struct zns_shortcuts *self = &shell->shortcuts;
  struct zn_server *server = zn_server_get_singleton();
  const char *runtime = getenv("XDG_RUNTIME_DIR");
  if (runtime == NULL) return;
  char path[512];
  snprintf(path, sizeof path, "%s/zen-shortcuts", runtime);
  FILE *file = fopen(path, "r");
  if (file == NULL) return;  // not written yet: keep what there is

  zns_shortcuts_clear(self);
  int count = 0;
  char line[512];
  while (fgets(line, sizeof line, file)) {
    int repeat = 0, start = 0;
    unsigned modifiers = 0, keysym = 0;
    line[strcspn(line, "\n")] = '\0';
    if (line[0] == '#' || sscanf(line, "%d %u %u %n", &repeat, &modifiers,
                              &keysym, &start) < 3 ||
        keysym == 0 || start == 0 || line[start] == '\0')
      continue;
    struct zns_shortcut *shortcut = zalloc(sizeof *shortcut);
    if (shortcut == NULL) break;
    shortcut->shell = shell;
    shortcut->repeat = repeat == 1;
    shortcut->tells_release = repeat == 2 && line[start] == '!';
    shortcut->command = strdup(line + start);
    shortcut->binding = zn_input_manager_add_keysym_binding(
        server->input_manager, keysym, modifiers, zns_shortcut_handle_key,
        shortcut);
    if (shortcut->binding == NULL || shortcut->command == NULL) {
      if (shortcut->binding) zn_binding_destroy(shortcut->binding);
      free(shortcut->command);
      free(shortcut);
      break;
    }
    wl_list_insert(&self->list, &shortcut->link);
    count++;
  }
  fclose(file);
  zn_info("Shortcuts: %d", count);
}

void
zns_shortcuts_init(struct zn_shell *shell)
{
  struct zns_shortcuts *self = &shell->shortcuts;
  struct zn_server *server = zn_server_get_singleton();
  wl_list_init(&self->list);
  self->repeating = NULL;
  self->repeat_timer =
      wl_event_loop_add_timer(server->loop, zns_shortcuts_handle_repeat, self);
  self->key_released_listener.notify = zns_shortcuts_handle_key_released;
  wl_signal_add(&server->input_manager->events.key_released,
      &self->key_released_listener);
  zns_shortcuts_reload(shell);
}

void
zns_shortcuts_fini(struct zn_shell *shell)
{
  struct zns_shortcuts *self = &shell->shortcuts;
  if (self->key_released_listener.notify == NULL) return;  // never set up
  // the input manager is gone by now, and the bindings and its signals
  // with it: only what is ours is freed
  struct zns_shortcut *shortcut, *tmp;
  wl_list_for_each_safe (shortcut, tmp, &self->list, link) {
    free(shortcut->command);
    free(shortcut);
  }
  if (self->repeat_timer) wl_event_source_remove(self->repeat_timer);
}
