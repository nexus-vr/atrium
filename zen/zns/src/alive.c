#include "zns/alive.h"

#include <stdio.h>
#include <zen-common.h>

#include "zen/hook.h"
#include "zen/protocols/windows.h"
#include "zen/server.h"
#include "zns/shell.h"
#include "zns/view.h"
#include "zns/window-list.h"

#define LOOK_MSEC 250

static void
zns_alive_tell(struct zns_view *view)
{
  char word[40];
  // so that it is in the file by then
  zns_window_list_publish(zn_server_get_singleton()->shell->window_list);
  snprintf(word, sizeof word, "not-responding:%lu", zns_view_get_id(view));
  zn_hook_run("shortcut", word);
  view->alive.told_msec = zn_server_now_msec();
}

static int
zns_alive_handle_timer(void *data)
{
  struct zn_shell *shell = data;
  struct zns_view *view;
  bool waiting = false;
  wl_list_for_each (view, &shell->view_list, link) {
    if (view->alive.asked_msec == 0) continue;
    if (!zn_view_is_pinged(view->zn_view)) {
      view->alive.asked_msec = 0;
      view->alive.answers = true;
      view->alive.stuck = false;
      continue;
    }
    waiting = true;
    // (one that never has answered is still starting, or doesn't know how)
    if (view->alive.stuck || !view->alive.answers ||
        zn_server_now_msec() - view->alive.asked_msec <
            shell->settings.check_alive_msec)
      continue;
    view->alive.stuck = true;
    zns_alive_tell(view);
  }
  if (waiting) wl_event_source_timer_update(shell->alive_timer, LOOK_MSEC);
  return 0;
}

void
zns_alive_ask(struct zns_view *view)
{
  struct zn_server *server = zn_server_get_singleton();
  struct zn_shell *shell = server->shell;
  int64_t now = zn_server_now_msec();
  if (shell->settings.check_alive_msec <= 0 || !zns_desktop_is_app(view))
    return;
  if (view->alive.stuck &&  // they chose to wait
      now - view->alive.told_msec > shell->settings.check_alive_msec)
    zns_alive_tell(view);
  if (view->alive.asked_msec != 0) return;
  if (shell->alive_timer == NULL)
    shell->alive_timer =
        wl_event_loop_add_timer(server->loop, zns_alive_handle_timer, shell);
  if (shell->alive_timer == NULL) return;
  zn_view_ping(view->zn_view);
  view->alive.asked_msec = now;
  wl_event_source_timer_update(shell->alive_timer, LOOK_MSEC);
}

void
zns_alive_fini(struct zn_shell *shell)
{
  if (shell->alive_timer) wl_event_source_remove(shell->alive_timer);
}
