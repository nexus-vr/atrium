#include "zns/focus.h"

#include <linux/input-event-codes.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_xdg_activation_v1.h>
#include <zen-common.h>

#include "zen/input/input-manager.h"
#include "zen/input/seat.h"
#include "zen/scene.h"
#include "zen/server.h"
#include "zns/shell.h"
#include "zns/view.h"
#include "zns/window-list.h"

// a key let go this soon after something was pressed before it
#define TAIL_MSEC 300
#define JUST_NOW_MSEC 1000
// an app that has been running for longer opens a window by itself, or was
// asked to by another one
#define START_MSEC 60000

#define COMMANDS (WLR_MODIFIER_CTRL | WLR_MODIFIER_ALT | WLR_MODIFIER_LOGO)

static struct wlr_seat *
zns_focus_get_seat(void)
{
  return zn_server_get_singleton()->input_manager->seat->wlr_seat;
}

static void
zns_focus_handle_key_released(struct wl_listener *listener, void *data)
{
  struct zns_focus *self =
      zn_container_of(listener, self, key_released_listener);
  struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(zns_focus_get_seat());
  uint32_t *key = data;  // nullable
  if (keyboard == NULL) return;
  // Enter: a command line, a link; what comes is what was asked for
  if ((wlr_keyboard_get_modifiers(keyboard) & COMMANDS) ||
      (key && (*key == KEY_ENTER || *key == KEY_KPENTER)))
    self->commanded = true;
  if (keyboard->num_keycodes > 0) return;  // more are held

  if (self->commanded) {
    self->asked_msec = zn_server_now_msec();
  } else {
    self->typed_msec = zn_server_now_msec();
    self->serials[0] = self->serials[1];
    self->serials[1] =
        wl_display_get_serial(zn_server_get_singleton()->display);
  }
  self->commanded = false;
}

void
zns_focus_note_command(struct zn_shell *shell)
{
  shell->focus.commanded = true;
  shell->focus.asked_msec = zn_server_now_msec();
}

/** When that process started (zn_server_now_msec()); 0: not known. */
static int64_t
zns_focus_get_start(int pid)
{
  char path[32], stat[1024];
  snprintf(path, sizeof path, "/proc/%d/stat", pid);
  FILE *file = fopen(path, "r");
  if (file == NULL) return 0;
  size_t length = fread(stat, 1, sizeof stat - 1, file);
  fclose(file);
  stat[length] = '\0';

  // after the name, which is in brackets: the 20th is the start, in ticks
  char *field = strrchr(stat, ')');
  unsigned long long ticks = 0;
  for (int i = 0; field && i < 20; i++) field = strchr(field + 1, ' ');
  if (field == NULL || sscanf(field, "%llu", &ticks) != 1) return 0;
  struct timespec now;
  clock_gettime(CLOCK_BOOTTIME, &now);
  int64_t age = now.tv_sec * 1000 + now.tv_nsec / 1000000 -
                (int64_t)(ticks * 1000 / sysconf(_SC_CLK_TCK));
  return zn_server_now_msec() - age;
}

/** Whether the user types into another app's window, and hasn't clicked
 * anything or given a command since. */
static bool
zns_focus_is_typing(struct zn_shell *shell, struct zn_view *view)
{
  struct zns_focus *self = &shell->focus;
  struct zn_scene *scene = zn_server_get_singleton()->scene;
  struct zns_view *focused = zns_desktop_find(shell, scene->focused_view);
  if (focused == NULL || !zns_desktop_is_app(focused) ||
      self->typed_msec <= self->asked_msec ||
      self->typed_msec <= shell->desktop.clicked_msec ||
      self->typed_msec <= scene->focused_msec + TAIL_MSEC ||
      zns_view_get_pid(view) == zns_view_get_pid(focused->zn_view))
    return false;
  // a dialog another program shows for that window
  struct wlr_surface *parent =
      view->impl->get_parent ? view->impl->get_parent(view) : NULL;
  struct zns_view *window;
  wl_list_for_each (window, &shell->view_list, link) {
    if (parent && window->zn_view->surface == parent &&
        zns_view_get_root(window) == zns_view_get_root(focused))
      return false;
  }
  return true;
}

bool
zns_focus_waits(struct zn_shell *shell, struct zn_view *view)
{
  if (!zns_focus_is_typing(shell, view)) return false;
  int64_t now = zn_server_now_msec();
  int64_t start = zns_focus_get_start(zns_view_get_pid(view));
  if (now - start > START_MSEC) start = now - JUST_NOW_MSEC;
  return shell->focus.typed_msec > start + TAIL_MSEC;
}

void
zn_shell_request_activate(struct zn_shell *shell, struct zn_view *zn_view,
    struct wlr_xdg_activation_token_v1 *token)
{
  struct zns_focus *self = &shell->focus;
  struct zns_view *view = zns_desktop_find(shell, zn_view);
  if (view == NULL || view->is_bar || view->is_launcher) return;
  // the click or key it goes back to, if the app says so
  bool before = token && token->seat
                    ? (int32_t)(self->serials[0] - token->serial) > 0
                    : self->typed_msec > zn_server_now_msec() - JUST_NOW_MSEC;
  if (before && zns_focus_is_typing(shell, zn_view))
    view->attention = true;
  else
    zns_window_list_show(view);
}

void
zn_shell_set_attention(
    struct zn_shell *shell, struct zn_view *zn_view, bool attention)
{
  struct zns_view *view = zns_desktop_find(shell, zn_view);
  if (view)
    view->attention =
        attention &&
        zn_view != zn_server_get_singleton()->scene->focused_view;
}

/* --- focus-mode ----------------------------------------------------------- */

bool
zns_focus_is_lent(struct zn_shell *shell)
{
  return shell->focus.lent != NULL &&
         shell->focus.lent == zn_server_get_singleton()->scene->focused_view;
}

void
zns_focus_follow_ray(struct zn_shell *shell, struct zns_node *node)
{
  struct zns_focus *self = &shell->focus;
  struct zn_server *server = zn_server_get_singleton();
  struct zns_view *focused =
      zns_desktop_find(shell, server->scene->focused_view);
  if (shell->settings.focus_mode == ZNS_FOCUS_CLICK || server->screen_locked ||
      server->input_manager->seat->pressing_button_count > 0 ||
      zns_overview_is_open(shell) || shell->home.bar.menu_open ||
      (focused && !zns_desktop_is_app(focused)))
    return;

  struct zns_view *view =
      node && node->type == ZNS_NODE_VIEW ? node->user_data : NULL;
  if (node == NULL && shell->settings.focus_mode == ZNS_FOCUS_MOUSE)
    zn_scene_set_focused_view(server->scene, NULL);
  if (view == NULL || view == focused || !zns_desktop_is_app(view)) return;
  zn_scene_set_focused_view(server->scene, view->zn_view);
  self->lent = server->scene->focused_view;
  wl_event_source_timer_update(self->raise_timer,
      shell->settings.auto_raise ? shell->settings.auto_raise_msec + 1 : 0);
}

static int
zns_focus_handle_raise_timer(void *data)
{
  struct zn_shell *shell = data;
  if (!zns_focus_is_lent(shell)) return 0;
  shell->focus.lent = NULL;
  zns_desktop_note_used(shell);
  zns_desktop_restack(shell, false);
  return 0;
}

void
zns_focus_init(struct zn_shell *shell)
{
  struct zns_focus *self = &shell->focus;
  struct zn_server *server = zn_server_get_singleton();
  self->raise_timer = wl_event_loop_add_timer(
      server->loop, zns_focus_handle_raise_timer, shell);
  self->key_released_listener.notify = zns_focus_handle_key_released;
  wl_signal_add(&server->input_manager->events.key_released,
      &self->key_released_listener);
}

void
zns_focus_fini(struct zn_shell *shell)
{
  // (the input manager is gone by now, and its signals with it)
  if (shell->focus.raise_timer)
    wl_event_source_remove(shell->focus.raise_timer);
}
