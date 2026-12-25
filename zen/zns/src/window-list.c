#include "zns/window-list.h"
#include "zns/places.h"
#include "zen/screen/xwayland.h"

#include <cglm/quat.h>
#include <cglm/vec3.h>
#include <errno.h>
#include <math.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>
#include <linux/input-event-codes.h>
#include <time.h>
#include <wayland-server-core.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_surface.h>

#include "zen-common.h"
#include "zen/input/input-manager.h"
#include "zen/input/seat.h"
#include "zen/protocols/windows.h"
#include "zen/scene.h"
#include "zen/server.h"
#include "zns/shell.h"
#include "zns/tiling.h"
#include "zns/frame.h"
#include "zns/home.h"
#include "zns/overview.h"
#include "zns/verbs.h"
#include "zns/view.h"
#include "zen/xr-input.h"

#define WINDOW_LIST_POLL_MS 300
#define WINDOW_LIST_MAX 65536

struct zns_window_list {
  struct wl_event_source *timer;
  struct wl_event_source *control_source;
  int control_fd;
  char *list_path;
  char *shell_path;  // zen-shell.json: where the user is, tiling
  char *last_shell;
  // the window an agent acts on wears a focus ring for a moment
  struct wl_event_source *attend_timer;
  struct wl_event_source *hide_timer;  // shows hidden windows again
  unsigned long attend_id;
  char *control_path;
  char *last;          // the JSON last written
  char pending[1024];  // a partly read command
  size_t pending_len;
};

static void
append_json_string(char *buffer, size_t size, size_t *len, const char *text)
{
  if (*len + 2 >= size) return;
  buffer[(*len)++] = '"';
  for (const char *c = text ? text : ""; *c && *len + 3 < size; c++) {
    if (*c == '"' || *c == '\\') buffer[(*len)++] = '\\';
    if ((unsigned char)*c < 0x20) continue;
    buffer[(*len)++] = *c;
  }
  buffer[(*len)++] = '"';
  buffer[*len] = '\0';
}

/** Where the user is and faces, for placing windows relative to them. */
static bool
head_frame(vec3 head, vec3 forward)
{
  struct zn_server *server = zn_server_get_singleton();
  versor rotation;
  glm_vec3_copy((vec3){0, 0, -1}, forward);
  if (zn_xr_input_get_head_pose(server->xr_input, head, rotation)) {
    glm_quat_rotatev(rotation, forward, forward);
  } else {
    glm_vec3_copy((vec3){0, 1.2f, 0}, head);
  }
  forward[1] = 0;
  if (glm_vec3_norm(forward) < 0.1f) glm_vec3_copy((vec3){0, 0, -1}, forward);
  glm_vec3_normalize(forward);
  return true;
}

static void
zns_window_list_publish_shell(struct zns_window_list *self)
{
  struct zn_server *server = zn_server_get_singleton();
  vec3 head, forward;
  head_frame(head, forward);
  // the overview, the window that stands out, and where each workspace above
  // it is
  static const char *const modes[] = {[ZNS_OVERVIEW_BROWSE] = "browse",
      [ZNS_OVERVIEW_WINDOWS] = "windows",
      [ZNS_OVERVIEW_APPS] = "apps",
      [ZNS_OVERVIEW_GROUP] = "group",
      [ZNS_OVERVIEW_BESIDE] = "beside"};
  char overview[64 + 32 * ZNS_WORKSPACE_MAX] = "";
  size_t length = 0;
  struct zns_view *chosen = zns_overview_get_chosen(server->shell);
  if (zns_overview_is_open(server->shell))
    length = sprintf(overview, ",\"overview\":\"%s\",\"chosen\":%lu",
        modes[server->shell->overview.mode],
        chosen ? zns_view_get_id(chosen) : 0);
  const struct zns_strip *strip = &server->shell->strip;
  for (int i = 0; i < strip->count; i++)
    length += sprintf(overview + length, "%s[%.3f,%.3f,%.3f]%s",
        i == 0 ? ",\"strip\":[" : ",", strip->frames[i].center[0],
        strip->frames[i].center[1], strip->frames[i].center[2],
        i == strip->count - 1 ? "]" : "");
  // where the window that is carried would fill the wall
  char ghost[160] = "";
  const struct zns_snap_ghost *shown = &server->shell->snap_ghost;
  if (shown->where != ZNS_SNAP_NONE)
    snprintf(ghost, sizeof ghost,
        ",\"ghost\":{\"where\":\"%s\",\"center\":[%.3f,%.3f,%.3f],"
        "\"width\":%.3f,\"height\":%.3f}",
        zns_snap_names[shown->where], shown->center[0], shown->center[1],
        shown->center[2], shown->size[0], shown->size[1]);
  char json[1024];
  snprintf(json, sizeof json,
      "{\"head\":[%.2f,%.2f,%.2f],\"forward\":[%.2f,%.2f,%.2f],"
      "\"tiling\":%s,\"immersive\":%s,\"workspace\":%d,"
      "\"workspaces\":%d,\"active\":%lld,\"awake\":%s%s%s}\n",
      head[0], head[1], head[2], forward[0], forward[1], forward[2],
      zns_tiling_is_enabled(server->shell) ? "true" : "false",
      server->display_system == ZN_DISPLAY_SYSTEM_IMMERSIVE ? "true" : "false",
      server->shell->desktop.current + 1,
      zns_desktop_workspace_count(server->shell),
      // when you last did something (CLOCK_MONOTONIC seconds), and whether a
      // film keeps the desktop awake
      (long long)(server->last_activity_msec / 1000),
      zn_server_idle_inhibited() ? "true" : "false", overview, ghost);
  if (self->last_shell && strcmp(self->last_shell, json) == 0) return;
  char tmp[4096];
  snprintf(tmp, sizeof tmp, "%s.tmp", self->shell_path);
  FILE *file = fopen(tmp, "w");
  if (file) {
    fputs(json, file);
    fclose(file);
    rename(tmp, self->shell_path);
  }
  free(self->last_shell);
  self->last_shell = strdup(json);
}

void
zns_window_list_publish(struct zns_window_list *self)
{
  struct zn_server *server = zn_server_get_singleton();
  char *json = malloc(WINDOW_LIST_MAX);
  if (json == NULL) return;
  size_t len = 0;
  len += snprintf(json + len, WINDOW_LIST_MAX - len, "[");

  zns_dialogs_follow(server->shell);
  zns_panels_follow(server->shell);
  zns_desktop_note_used(server->shell);

  bool first = true;
  struct zns_view *view;
  wl_list_for_each_reverse (view, &server->shell->view_list, link) {
    struct zn_view *zn_view = view->zn_view;
    bool pointed = server->shell->ray_focus == view->node;
    if (view->pointed && !pointed) {
      struct timespec now;
      clock_gettime(CLOCK_REALTIME, &now);
      view->pointed_left = (double)now.tv_sec + now.tv_nsec / 1e9;
    }
    view->pointed = pointed;
    const char *app_id =
        zn_view->impl->get_app_id ? zn_view->impl->get_app_id(zn_view) : NULL;
    zns_view_note_place(view);
    zns_frame_update(view);
    if (len + 1024 >= WINDOW_LIST_MAX) break;
    len += snprintf(json + len, WINDOW_LIST_MAX - len, "%s{\"id\":%lu,\"app_id\":",
        first ? "" : ",", zns_view_get_id(view));
    append_json_string(json, WINDOW_LIST_MAX, &len, app_id);
    pid_t pid = 0;
    if (zn_view->surface && zn_view->surface->resource) {
      wl_client_get_credentials(
          wl_resource_get_client(zn_view->surface->resource), &pid, NULL, NULL);
    }
    const char *title =
        zn_view->impl->get_title ? zn_view->impl->get_title(zn_view) : NULL;
    len += snprintf(json + len, WINDOW_LIST_MAX - len, ",\"title\":");
    append_json_string(json, WINDOW_LIST_MAX, &len, title);
    // the content's size (without client-side shadows): what "resize"
    // takes, and what clicks and captures measure in
    struct wlr_fbox fbox;
    zn_view_get_view_fbox(zn_view, &fbox);
    // never NaN in the JSON (a broken pose would hide every window)
    float c[3];
    for (int i = 0; i < 3; i++) {
      c[i] = isfinite(zn_view->floating.center[i]) ? zn_view->floating.center[i]
                                                   : 0.f;
    }
    float ppm = isfinite(zn_view->floating.pixel_per_meter)
                    ? zn_view->floating.pixel_per_meter
                    : 0.f;
    len += snprintf(json + len, WINDOW_LIST_MAX - len,
        ",\"pid\":%d,\"focused_at\":%lu,\"focused\":%s,\"width\":%d,"
        "\"height\":%d,\"placed\":%s,\"center\":[%.3f,%.3f,%.3f],"
        "\"pixel_per_meter\":%.1f,\"pointed\":%s,\"pointed_left\":%.1f,"
        "\"locked\":%s,\"fullscreen\":%s,\"tiled\":%s,\"untiled\":%s,"
        "\"minimized\":%s,\"maximized\":%s,\"workspace\":%d,\"sticky\":%s,"
        "\"above\":%s,\"attention\":%s,\"stuck\":%s,"
        "\"kind\":\"%s\"",
        (int)pid, (unsigned long)view->focused_at,
        server->scene->focused_view == zn_view ? "true" : "false",
        (int)fbox.width, (int)fbox.height,
        zn_view->floating.placed ? "true" : "false", c[0], c[1], c[2],
        ppm, pointed ? "true" : "false",
        isfinite(view->pointed_left) ? view->pointed_left : 0.f, zn_view->floating.locked ? "true" : "false",
        zn_view->fullscreen.active ? "true" : "false",
        zns_tiling_has(server->shell, view) ? "true" : "false",
        view->untiled ? "true" : "false",
        zn_view->floating.minimized ? "true" : "false",
        view->snap.where == ZNS_SNAP_MAXIMIZED ? "true" : "false",
        view->workspace + 1, view->sticky ? "true" : "false",
        zns_view_get_root(view)->above ? "true" : "false",
        view->attention ? "true" : "false",
        view->alive.stuck ? "true" : "false",
        view->is_bar        ? "bar"
        : view->is_launcher ? "launcher"
        : zns_home_is_assistant(zn_view) ? "assistant"
        : zns_lock_is_panel(zn_view) ? "lock"
        : zns_view_is_panel(view) ? "panel"
                            : "app");
    {
      // an X11 app (Xwayland): its own process, and its X window id, so
      // tools can type into it the X way (xdotool) and find it with X tools
      int x_pid = 0;
      uint32_t xid = 0;
      if (zn_xwayland_view_get_x11(zn_view, &x_pid, &xid)) {
        len += snprintf(json + len, WINDOW_LIST_MAX - len,
            ",\"x11\":true,\"x11_pid\":%d,\"x11_window\":%u", x_pid, xid);
      }
    }
    struct zns_view *parent = zns_view_get_parent(view);
    if (parent) {  // a dialog of that window
      len += snprintf(json + len, WINDOW_LIST_MAX - len,
          ",\"parent\":%lu,\"modal\":%s", zns_view_get_id(parent),
          zn_view_is_modal(zn_view) ? "true" : "false");
    }
    if (view->is_bar) {
      // its height, degrees from eye level: it opens its menus upward when low
      len += snprintf(json + len, WINDOW_LIST_MAX - len, ",\"elevation\":%.1f",
          zns_home_bar_get_elevation(&server->shell->home) * 180.f / GLM_PIf);
    }
    len += snprintf(json + len, WINDOW_LIST_MAX - len, "}");
    first = false;
  }
  len += snprintf(json + len, WINDOW_LIST_MAX - len, "]\n");
  zns_places_save(false);
  zns_desktop_tidy_workspaces(server->shell);
  zns_desktop_restack(server->shell, false);

  zns_window_list_publish_shell(self);

  if (self->last && strcmp(self->last, json) == 0) {
    free(json);
    return;
  }

  char tmp[4096];
  snprintf(tmp, sizeof tmp, "%s.tmp", self->list_path);
  FILE *file = fopen(tmp, "w");
  if (file) {
    fputs(json, file);
    fclose(file);
    rename(tmp, self->list_path);
  }
  free(self->last);
  self->last = json;
}

struct zns_view *
zns_window_list_find(unsigned long id)
{
  struct zn_server *server = zn_server_get_singleton();
  struct zns_view *view;
  wl_list_for_each (view, &server->shell->view_list, link) {
    if (zns_view_get_id(view) == id) return view;
  }
  return NULL;
}

static void
zns_window_list_set_attended(unsigned long id, bool on)
{
  struct zns_view *view = zns_window_list_find(id);
  if (view == NULL || view->zn_view->floating.agent_highlighted == on) return;
  view->zn_view->floating.agent_highlighted = on;
  zn_view_commit_appearance(view->zn_view);
}

static int
zns_window_list_handle_hide_timer(void *data)
{
  UNUSED(data);
  struct zn_server *server = zn_server_get_singleton();
  struct zns_view *view;
  wl_list_for_each (view, &server->shell->view_list, link) {
    struct zn_view *zn_view = view->zn_view;
    if (!zn_view->floating.hidden || zns_home_is_faded(view)) continue;
    zn_view->floating.hidden = false;
    zn_view->appearance_damage |= ZNA_VIEW_DAMAGE_GEOMETRY;
    zn_view_commit_appearance(zn_view);
  }
  return 0;
}

static int
zns_window_list_handle_attend_timer(void *data)
{
  struct zns_window_list *self = data;
  zns_window_list_set_attended(self->attend_id, false);
  self->attend_id = 0;
  return 0;
}

static uint32_t
now_msec(void)
{
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

/**
 * Agent pointer input: a click or scroll at (x, y) in the window's own
 * coordinates (its content's top-left, as accessibility reports positions).
 * `button`: 1 left, 2 middle, 3 right; `count` 2 = double click; for
 * scrolling `count` is the amount (positive = down).
 */
static void
zns_window_list_pointer(struct zn_view *view, bool scroll, float x, float y,
    int button, int count)
{
  struct zn_server *server = zn_server_get_singleton();
  struct wlr_seat *seat = server->input_manager->seat->wlr_seat;
  struct wlr_box geometry;
  view->impl->get_window_geom(view, &geometry);
  double surface_x, surface_y;
  struct wlr_surface *surface = view->impl->get_wlr_surface_at(view,
      geometry.x + x, geometry.y + y, &surface_x, &surface_y);
  if (surface == NULL) return;

  zn_scene_set_focused_view(server->scene, view);
  uint32_t time = now_msec();
  wlr_seat_pointer_enter(seat, surface, surface_x, surface_y);
  wlr_seat_pointer_send_motion(seat, time, surface_x, surface_y);
  wlr_seat_pointer_send_frame(seat);
  if (scroll) {
    wlr_seat_pointer_send_axis(seat, time, WLR_AXIS_ORIENTATION_VERTICAL,
        count * 15.0, count, WLR_AXIS_SOURCE_WHEEL);
    wlr_seat_pointer_send_frame(seat);
    return;
  }
  uint32_t code = button == 3 ? BTN_RIGHT : button == 2 ? BTN_MIDDLE : BTN_LEFT;
  for (int i = 0; i < (count < 1 ? 1 : count > 3 ? 3 : count); i++) {
    wlr_seat_pointer_send_button(
        seat, time, code, WLR_BUTTON_PRESSED);
    wlr_seat_pointer_send_frame(seat);
    wlr_seat_pointer_send_button(
        seat, time + 1, code, WLR_BUTTON_RELEASED);
    wlr_seat_pointer_send_frame(seat);
    time += 2;
  }
}

/** Whether the window is placed where the user can see it without turning
 * (within about 50 degrees of where they face, at a sensible distance). */
static bool
zns_window_list_in_view(struct zn_view *zn_view)
{
  struct zn_server *server = zn_server_get_singleton();
  if (!zn_view->floating.placed) return false;
  vec3 head, forward = {0, 0, -1};
  versor rotation;
  if (!zn_xr_input_get_head_pose(server->xr_input, head, rotation)) return true;
  glm_quat_rotatev(rotation, forward, forward);
  forward[1] = 0;
  if (glm_vec3_norm(forward) < 0.1f) return true;
  glm_vec3_normalize(forward);
  vec3 to_window;
  glm_vec3_sub(zn_view->floating.center, head, to_window);
  float distance = glm_vec3_norm(to_window);
  if (!isfinite(distance) || distance > 4.5f || distance < 0.3f) return false;
  if (fabsf(to_window[1]) / distance > 0.7f) return false;  // far above or below
  to_window[1] = 0;
  if (glm_vec3_norm(to_window) < 0.05f) return true;
  glm_vec3_normalize(to_window);
  return glm_vec3_dot(to_window, forward) > cosf(glm_rad(50.f));
}

/** "next", "prev", "last" or a number from 1: a workspace, from 0. */
static int
zns_window_list_workspace(struct zn_shell *shell, const char *word)
{
  if (strcmp(word, "next") == 0) return shell->desktop.current + 1;
  if (strcmp(word, "prev") == 0) return shell->desktop.current - 1;
  if (strcmp(word, "last") == 0) return ZNS_WORKSPACE_MAX;
  return atoi(word) - 1;
}

void
zns_window_list_show(struct zns_view *view)
{
  struct zn_server *server = zn_server_get_singleton();
  struct zn_view *zn_view = view->zn_view;
  struct zns_view *window = zns_view_get_root(view);  // a dialog comes along
  zns_overview_make_way(server->shell, view);
  zns_alive_ask(view);
  window->comes_up = true;
  if (zn_view_is_absent(zn_view)) zn_shell_reveal_view(server->shell, zn_view);
  if (server->display_system == ZN_DISPLAY_SYSTEM_IMMERSIVE &&
      !zns_tiling_has(server->shell, window) &&
      !window->zn_view->floating.locked &&
      !zns_window_list_in_view(window->zn_view)) {
    zns_view_place_in_front(window);
  }
  zn_scene_set_focused_view(server->scene, zn_view);
}

/** "cycle windows|group [back]": the next window here (of the same app). */
static void
zns_window_list_cycle(bool group, bool back)
{
  struct zn_server *server = zn_server_get_singleton();
  if (group && zns_switcher_go(
                   server->shell, ZNS_OVERVIEW_GROUP, back ? -1 : 1))
    return;  // Alt or Super is held: they are shown until it is let go
  struct zns_view *all[64], *view;
  int count = 0, at = -1;
  const char *app = NULL;
  wl_list_for_each (view, &server->shell->view_list, link) {
    if (view->zn_view == server->scene->focused_view &&
        view->zn_view->impl->get_app_id)
      app = view->zn_view->impl->get_app_id(view->zn_view);
  }
  wl_list_for_each (view, &server->shell->view_list, link) {
    struct zn_view *zn_view = view->zn_view;
    if (!zns_desktop_is_app(view) || zn_view_is_absent(zn_view)) continue;
    const char *other =
        zn_view->impl->get_app_id ? zn_view->impl->get_app_id(zn_view) : NULL;
    if (group && (!app || !other || strcmp(app, other) != 0)) continue;
    if (count == 64) break;
    if (zn_view == server->scene->focused_view) at = count;
    all[count++] = view;
  }
  if (count == 0) return;
  int next = at < 0 ? 0 : (at + (back ? count - 1 : 1)) % count;
  zns_window_list_show(all[next]);
}

static void
zns_window_list_run(struct zns_window_list *self, const char *line)
{
  struct zn_server *server = zn_server_get_singleton();
  char verb[16], word[16] = "";
  unsigned long id;

  // "VERB focused ...": the window with the keyboard; a key sent that
  char rewritten[512];
  bool by_key = false;
  const char *space = strchr(line, ' ');
  if (space && strncmp(space, " focused", 8) == 0 &&
      (space[8] == '\0' || space[8] == ' ') && server->shell) {
    struct zns_view *focused = NULL, *each;
    wl_list_for_each (each, &server->shell->view_list, link) {
      if (each->zn_view == server->scene->focused_view) focused = each;
    }
    if (focused == NULL || !zns_desktop_is_app(focused)) return;
    snprintf(rewritten, sizeof rewritten, "%.*s %lu%s", (int)(space - line),
        line, zns_view_get_id(focused), space + 8);
    line = rewritten;
    by_key = true;
  }
  if (strncmp(line, "ray", 3) == 0 &&
      (line[3] == '\0' || line[3] == '\n')) {  // diagnostics: where it points
    struct zn_ray *ray = server->scene->ray;
    struct zns_node *focus = server->shell ? server->shell->ray_focus : NULL;
    zn_info("Ray: hand %d, origin %.2f %.2f %.2f, direction %.2f %.2f %.2f, "
            "length %.2f, buttons held %d, on %s",
        server->xr_input ? server->xr_input->active_hand : -2, ray->origin[0],
        ray->origin[1], ray->origin[2], ray->direction[0], ray->direction[1],
        ray->direction[2], ray->length,
        server->input_manager->seat->pressing_button_count,
        focus ? (focus->type == ZNS_NODE_VIEW ? "a window" : "something")
              : "nothing");
    return;
  }
  if (strncmp(line, "screen-lock", 11) == 0) {
    // "screen-lock", "screen-lock on", "screen-lock off"
    sscanf(line, "%15s %15s", verb, word);
    if (server->shell) zns_lock_set(server->shell, strcmp(word, "off") != 0);
    return;
  }
  if (strncmp(line, "idle-lock ", 10) == 0) {
    int minutes = 0;
    if (sscanf(line + 10, "%d", &minutes) == 1 && server->shell) {
      zns_lock_set_idle_minutes(server->shell, minutes);
    }
    return;
  }
  // the system keeps the session awake (logind idle inhibitors, the bar)
  if (strncmp(line, "idle-inhibit ", 13) == 0) {
    bool on = atoi(line + 13) != 0;
    if (on != server->idle_inhibited_by_system) {
      server->idle_inhibited_by_system = on;
      if (!on) zn_server_note_activity();
      zn_info("System idle inhibit: %s", on ? "on" : "off");
    }
    return;
  }
  // words from the tables in verbs-*.c
  if (zns_verbs_run(server->shell, line, server->screen_locked)) {
    zns_window_list_publish(self);
    return;
  }
  // behind the lock screen nothing else is done (looks still follow)
  if (server->screen_locked && strncmp(line, "theme ", 6) != 0) {
    zn_warn("Screen locked: ignored \"%.40s\"", line);
    return;
  }
  if (strncmp(line, "tile", 4) == 0 && (line[4] == '\0' || line[4] == ' ' || line[4] == '\n')) {
    // "tile", "tile toggle", "tile on", "tile off"; "tile on keep" turns the
    // grid on leaving out the windows the user took out of it
    char how[16] = "";
    sscanf(line, "%15s %15s %15s", verb, word, how);
    bool on = zns_tiling_is_enabled(server->shell);
    if (strcmp(word, "on") == 0) {
      zns_tiling_set_enabled(server->shell, true, strcmp(how, "keep") != 0);
    } else if (strcmp(word, "off") == 0) {
      zns_tiling_set_enabled(server->shell, false, false);
    } else if (word[0] == '\0' || strcmp(word, "toggle") == 0) {
      zns_tiling_set_enabled(server->shell, !on, true);
    }
    zns_window_list_publish(self);
    return;
  }
  if (strncmp(line, "overview", 8) == 0) {
    // "overview", "overview toggle", "overview on", "overview off";
    // "overview search": on to the launcher, which gets what is typed from now
    sscanf(line, "%15s %15s", verb, word);
    if (strcmp(word, "search") == 0) {
      zns_switcher_search(server->shell);
      return;
    }
    bool open = server->shell->overview.mode == ZNS_OVERVIEW_BROWSE;
    bool want = strcmp(word, "on") == 0    ? true
                : strcmp(word, "off") == 0 ? false
                                           : !open;
    if (want && open) return;
    zns_overview_close(server->shell, NULL);
    if (want) zns_overview_open(server->shell, ZNS_OVERVIEW_BROWSE);
    return;
  }
  if (strncmp(line, "bar ", 4) == 0) {
    // "bar up", "bar down" (5 degrees), "bar elevation DEGREES";
    // "bar blur": the bar is done with the keyboard, back to the last window
    if (strncmp(line, "bar blur", 8) == 0) {
      struct zn_view *focused = server->scene->focused_view;
      if (focused == NULL || zns_home_is_bar(focused))
        zns_desktop_focus_next(server->shell, NULL);
      return;
    }
    float degrees = 0;
    float elevation = zns_home_bar_get_elevation(&server->shell->home);
    sscanf(line, "%15s %15s %f", verb, word, &degrees);
    if (strcmp(word, "up") == 0) {
      elevation += 5.f * GLM_PIf / 180.f;
    } else if (strcmp(word, "down") == 0) {
      elevation -= 5.f * GLM_PIf / 180.f;
    } else if (strcmp(word, "elevation") == 0) {
      elevation = degrees * GLM_PIf / 180.f;
    }
    zns_home_bar_set_elevation(&server->shell->home, elevation);
    zns_window_list_publish(self);
    return;
  }
  if (strncmp(line, "theme ", 6) == 0) {
    // "theme light", "theme dark" (zen-theme): window frames follow
    sscanf(line, "%15s %15s", verb, word);
    server->light_theme = strcmp(word, "light") == 0;
    struct zns_view *each;
    wl_list_for_each (each, &server->shell->view_list, link) {
      each->zn_view->appearance_damage |= ZNA_VIEW_DAMAGE_GEOMETRY;
      zn_view_commit_appearance(each->zn_view);
    }
    return;
  }
  if (strncmp(line, "menu ", 5) == 0) {
    // "menu open", "menu close": a bar menu that wants the stage (Agents)
    sscanf(line, "%15s %15s", verb, word);
    zns_home_set_menu(&server->shell->home, strcmp(word, "open") == 0);
    return;
  }
  if (strncmp(line, "shortcuts", 9) == 0) {  // "shortcuts reload"
    if (server->shell) zns_shortcuts_reload(server->shell);
    return;
  }
  if (strncmp(line, "workspace ", 10) == 0 && server->shell) {
    // "workspace N|next|prev|last" (N from 1)
    sscanf(line, "%15s %15s", verb, word);
    zns_desktop_switch_workspace(
        server->shell, zns_window_list_workspace(server->shell, word), true);
    zns_window_list_publish(self);
    return;
  }
  if (strncmp(line, "cycle", 5) == 0 && server->shell) {
    char how[16] = "";
    sscanf(line, "%15s %15s %15s", verb, word, how);
    zns_window_list_cycle(strcmp(word, "group") == 0, strcmp(how, "back") == 0);
    zns_window_list_publish(self);
    return;
  }
  if (sscanf(line, "%15s %lu", verb, &id) != 2) return;

  struct zns_view *view = zns_window_list_find(id);
  if (view == NULL) return;
  struct zn_view *zn_view = view->zn_view;
  float a = 0, b = 0, c = 0;
  int args = sscanf(line, "%*s %*u %f %f %f", &a, &b, &c);

  // a window put away or on another workspace comes back (or we go there)
  if (strcmp(verb, "front") == 0 && zn_view_is_absent(zn_view))
    zn_shell_reveal_view(server->shell, zn_view);

  if (strcmp(verb, "focus") == 0 || strcmp(verb, "show") == 0) {
    zns_window_list_show(view);
  } else if (strcmp(verb, "close") == 0) {
    zns_alive_ask(view);
    if (zn_view->impl->close) zn_view->impl->close(zn_view);
  } else if (strcmp(verb, "capture") == 0) {
    // "capture ID": the window's picture, to $XDG_RUNTIME_DIR/zen-capture-ID.png
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    char path[4096];
    snprintf(path, sizeof path, "%s/zen-capture-%lu.png", runtime ? runtime : "/tmp", id);
    if (!zn_view_capture_png(zn_view, path)) {
      char failed[4096];
      snprintf(failed, sizeof failed, "%s.failed", path);
      FILE *f = fopen(failed, "w");
      if (f) fclose(f);
    }
  } else if (strcmp(verb, "resize") == 0 && args >= 2 && a >= 1 && b >= 1) {
    // pixels; the app may keep a bigger minimum
    zn_view->impl->set_size(zn_view, a, b);
  } else if (strcmp(verb, "zoom") == 0 && args >= 1 && a > 0.05f &&
             zn_view->floating.placed) {
    // bigger or smaller in the world, same pixels: a = scale factor
    float ppm = zn_view->floating.pixel_per_meter / a;
    if (ppm < 200) ppm = 200;
    if (ppm > 6000) ppm = 6000;
    float times = ppm / zn_view->floating.pixel_per_meter;
    struct zns_view_lift lift = view->lift;  // in its own place, too
    zns_home_release_view(view);
    view->lift = lift;
    view->lift.pixel_per_meter *= times;
    view->snap.wall_pixel_per_meter *= times;
    zn_view_set_floating_pose(
        zn_view, zn_view->floating.center, zn_view->floating.rotation, ppm);
    zn_view_commit_appearance(zn_view);
    zns_ray_grab_refresh();
  } else if (strcmp(verb, "fullscreen") == 0 && server->shell &&
             server->display_system == ZN_DISPLAY_SYSTEM_IMMERSIVE &&
             !view->is_bar && !view->is_launcher &&
             !zns_home_is_docked(view)) {
    // fullscreen <id> [1|0|-1]: theatre on (default), off, or toggled
    bool on = args >= 1 ? (a < 0 ? !zn_view->fullscreen.active : a != 0)
                        : true;
    zns_home_set_theatre(&server->shell->home, view, on);
    if (on) zn_scene_set_focused_view(server->scene, zn_view);
    zns_tiling_schedule(server->shell);
  } else if (strcmp(verb, "lock") == 0) {
    // lock <id> [1|0]: pin the window where it is (1, the default) or free it
    zns_view_set_locked(view, args >= 1 ? a != 0 : true);
  } else if (((strcmp(verb, "place") == 0 && args >= 3) ||
                 (strcmp(verb, "move") == 0 && args >= 3)) &&
             zn_view->floating.locked) {
    // pinned by the user: stays where it is
  } else if ((strcmp(verb, "place") == 0 && args >= 3) ||
             (strcmp(verb, "move") == 0 && args >= 3)) {
    // place: around the user, relative to where they face now:
    //   a = degrees to the right (negative = left), b = meters up from eye
    //   level, c = meters away.  move: a world position in meters.
    vec3 head, forward, center;
    head_frame(head, forward);
    if (verb[0] == 'p') {
      float angle = a * (float)M_PI / 180.f;
      vec3 right = {-forward[2], 0, forward[0]};
      vec3 direction;
      glm_vec3_scale(forward, cosf(angle), direction);
      glm_vec3_muladds(right, sinf(angle), direction);
      if (c < 0.3f) c = 0.3f;
      glm_vec3_scale(direction, c, center);
      glm_vec3_add(head, center, center);
      center[1] += b;
    } else {
      glm_vec3_copy((vec3){a, b, c}, center);
    }
    vec3 was, to_user;
    versor rotation;
    float ppm;  // as big as in its own place
    zns_home_get_rest(view, was, rotation, &ppm);
    if (ppm <= 0) ppm = 1100.f;
    // face the user
    glm_vec3_sub(head, center, to_user);
    glm_quatv(rotation, atan2f(to_user[0], to_user[2]), (vec3){0, 1, 0});
    zns_home_release_view(view);
    zns_desktop_take_off(view);
    zn_view_set_floating_pose(zn_view, center, rotation, ppm);
    zn_view_commit_appearance(zn_view);
    zns_ray_grab_refresh();
  } else if (strcmp(verb, "mark") == 0) {
    // mark <id> <x> <y>: show where an AI clicked (surface pixels)
    // given like click's (from the window's visible edge); the ring is drawn
    // on the whole surface, shadow margin included
    struct wlr_box geometry;
    zn_view->impl->get_window_geom(zn_view, &geometry);
    if (args >= 2) zn_view_mark(zn_view, geometry.x + a, geometry.y + b);
  } else if (strcmp(verb, "hide") == 0) {
    // hide <id> [seconds]: left out of the picture (still in the layout) for
    // a few seconds, 5 by default, at most 30; 0 shows it again now. Zen
    // shows every hidden window again when the time is up, whatever the
    // caller does.
    float seconds = args >= 1 ? a : 5.f;
    if (seconds > 30.f) seconds = 30.f;
    bool hide = seconds > 0.f || zns_home_is_faded(view);
    if (zn_view->floating.hidden != hide) {
      zn_view->floating.hidden = hide;
      zn_view->appearance_damage |= ZNA_VIEW_DAMAGE_GEOMETRY;
      zn_view_commit_appearance(zn_view);
    }
    if (hide) {
      if (self->hide_timer == NULL) {
        self->hide_timer = wl_event_loop_add_timer(
            zn_server_get_singleton()->loop, zns_window_list_handle_hide_timer,
            self);
      }
      // the latest call sets when they all show again
      wl_event_source_timer_update(self->hide_timer, (int)(seconds * 1000.f));
    }
  } else if (strcmp(verb, "attend") == 0) {
    // attend <id> [ms]: an agent is working in this window
    struct zn_server *srv = zn_server_get_singleton();
    if (self->attend_id && self->attend_id != id)
      zns_window_list_set_attended(self->attend_id, false);
    self->attend_id = id;
    zns_window_list_set_attended(id, true);
    if (self->attend_timer == NULL) {
      self->attend_timer = wl_event_loop_add_timer(
          srv->loop, zns_window_list_handle_attend_timer, self);
    }
    wl_event_source_timer_update(self->attend_timer, args >= 1 ? (int)a : 1500);
  } else if (strcmp(verb, "click") == 0 && args >= 2) {
    // click <id> <x> <y> [button] [count]
    int button = 1, count = 1;
    sscanf(line, "%*s %*u %*f %*f %d %d", &button, &count);
    zns_window_list_pointer(zn_view, false, a, b, button, count);
  } else if (strcmp(verb, "scroll") == 0 && args >= 3) {
    // scroll <id> <x> <y> <amount>
    zns_window_list_pointer(zn_view, true, a, b, 0, (int)c);
  } else if (strcmp(verb, "front") == 0) {
    zns_overview_make_way(server->shell, view);
    zns_view_place_in_front(view);
    zn_scene_set_focused_view(server->scene, zn_view);
  } else if (strcmp(verb, "minimize") == 0) {
    // minimize <id> [1|0|-1]: put away (default), back, or toggled
    bool now = zn_view->floating.minimized;
    zns_desktop_set_minimized(
        server->shell, view, args >= 1 ? (a < 0 ? !now : a != 0) : true);
  } else if (strcmp(verb, "maximize") == 0) {
    // maximize <id> [1|0|-1]
    bool now = view->snap.where == ZNS_SNAP_MAXIMIZED;
    bool on = args >= 1 ? (a < 0 ? !now : a != 0) : true;
    zns_desktop_snap(
        server->shell, view, on ? ZNS_SNAP_MAXIMIZED : ZNS_SNAP_NONE);
  } else if (strcmp(verb, "snap") == 0) {
    // snap <id> left|right|top|bottom|top-left|...|max|none [ask]
    // ask: the user did it by hand, so what goes beside it?
    char how[16] = "";
    sscanf(line, "%*s %*u %15s %15s", word, how);
    for (int i = 0; i < ZNS_SNAP_COUNT; i++) {
      if (strcmp(word, zns_snap_names[i]) == 0)
        zns_desktop_snap(server->shell, view, (enum zns_snap)i);
    }
    if (by_key || strcmp(how, "ask") == 0)
      zns_desktop_offer_rest(server->shell, view);
  } else if (strcmp(verb, "sticky") == 0) {
    // sticky <id> [1|0|-1]: on every workspace
    zns_desktop_set_sticky(server->shell, view,
        args >= 1 ? (a < 0 ? !view->sticky : a != 0) : true);
  } else if (strcmp(verb, "send") == 0) {
    // send <id> N|next|prev|last [follow]: to another workspace
    char how[16] = "";
    sscanf(line, "%*s %*u %15s %15s", word, how);
    if (word[0])
      zns_desktop_move_to_workspace(server->shell, view,
          zns_window_list_workspace(server->shell, word),
          strcmp(how, "follow") == 0);
  } else if (strcmp(verb, "untile") == 0) {
    // untile <id> [1|0]: take it out of the grid (default) or let it back in
    zns_tiling_set_untiled(server->shell, view, args >= 1 ? a != 0 : true);
  }
  zns_window_list_publish(self);
}

static int
zns_window_list_handle_control(int fd, uint32_t mask, void *data)
{
  UNUSED(mask);
  struct zns_window_list *self = data;
  char buffer[512];
  ssize_t n;
  while ((n = read(fd, buffer, sizeof buffer)) > 0) {
    for (ssize_t i = 0; i < n; i++) {
      if (buffer[i] == '\n') {
        self->pending[self->pending_len] = '\0';
        zns_window_list_run(self, self->pending);
        self->pending_len = 0;
      } else if (self->pending_len + 1 < sizeof self->pending) {
        self->pending[self->pending_len++] = buffer[i];
      }
    }
  }
  return 0;
}

static int
zns_window_list_handle_timer(void *data)
{
  struct zns_window_list *self = data;
  zns_window_list_publish(self);
  wl_event_source_timer_update(self->timer, WINDOW_LIST_POLL_MS);
  return 0;
}

void
zns_window_list_command(struct zns_window_list *self, const char *line)
{
  if (self) zns_window_list_run(self, line);
}

struct zns_window_list *
zns_window_list_create(struct wl_event_loop *loop)
{
  const char *runtime = getenv("XDG_RUNTIME_DIR");
  if (runtime == NULL) return NULL;

  struct zns_window_list *self = calloc(1, sizeof *self);
  if (self == NULL) return NULL;
  self->control_fd = -1;

  if (asprintf(&self->list_path, "%s/zen-windows.json", runtime) < 0 ||
      asprintf(&self->control_path, "%s/zen-control", runtime) < 0 ||
      asprintf(&self->shell_path, "%s/zen-shell.json", runtime) < 0) {
    goto err;
  }

  unlink(self->control_path);
  if (mkfifo(self->control_path, 0600) == 0) {
    // read-write so the FIFO never reports end-of-file between writers
    self->control_fd = open(self->control_path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
  }
  if (self->control_fd >= 0) {
    self->control_source = wl_event_loop_add_fd(loop, self->control_fd,
        WL_EVENT_READABLE, zns_window_list_handle_control, self);
  } else {
    zn_warn("Window list: no control FIFO (%s)", strerror(errno));
  }

  self->timer = wl_event_loop_add_timer(loop, zns_window_list_handle_timer, self);
  if (self->timer) wl_event_source_timer_update(self->timer, WINDOW_LIST_POLL_MS);

  return self;

err:
  free(self->list_path);
  free(self->control_path);
  free(self->shell_path);
  free(self->last_shell);
  free(self);
  return NULL;
}

void
zns_window_list_destroy(struct zns_window_list *self)
{
  if (self == NULL) return;
  if (self->timer) wl_event_source_remove(self->timer);
  if (self->attend_timer) wl_event_source_remove(self->attend_timer);
  if (self->hide_timer) wl_event_source_remove(self->hide_timer);
  if (self->control_source) wl_event_source_remove(self->control_source);
  if (self->control_fd >= 0) close(self->control_fd);
  unlink(self->control_path);
  unlink(self->list_path);
  free(self->list_path);
  free(self->control_path);
  free(self->shell_path);
  free(self->last_shell);
  free(self->last);
  free(self);
}
