#include "zns/frame.h"

#include <cglm/mat4.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <string.h>
#include <wlr/util/edges.h>
#include <zen-common.h>

#include "zen/hook.h"
#include "zen/protocols/windows.h"
#include "zen/scene.h"
#include "zen/server.h"
#include "zns/ray-grab/view-move.h"
#include "zns/ray-grab/view-resize.h"
#include "zns/shell.h"
#include "zns/view.h"

// from press to press; a trigger is slower than a mouse button (400 there)
#define DOUBLE_PRESS_MS 500

static bool
zns_frame_is_maximized(struct zns_view *self)
{
  return self->snap.where == ZNS_SNAP_MAXIMIZED ||
         self->zn_view->fullscreen.active;
}

bool
zns_frame_can_maximize(struct zns_view *self)
{
  return zns_desktop_is_app(self) && !zns_view_is_dialog(self) &&
         !zn_view_has_fixed_size(self->zn_view);
}

/** The title shows while the ray is on the frame or carries the window. */
static bool
zns_frame_shows_title(struct zns_view *self)
{
  switch (self->hover_part) {
    case ZNS_VIEW_PART_NONE:
      return self->held && self->resizing == 0;
    case ZNS_VIEW_PART_CONTENT:
    case ZNS_VIEW_PART_RESIZE:
      return false;
    default:
      return true;
  }
}

void
zns_frame_update(struct zns_view *self)
{
  struct zn_shell *shell = zn_server_get_singleton()->shell;
  struct zn_view *view = self->zn_view;
  struct zn_view_frame frame;
  enum zns_view_part lit = self->hover_part;
  if (self->held && !zns_overview_has(self))  // it holds that, or a key does
    lit = self->resizing ? ZNS_VIEW_PART_RESIZE : ZNS_VIEW_PART_BAR;
  zn_view_set_bar_highlighted(view, lit == ZNS_VIEW_PART_BAR);
  zn_view_set_controls_highlighted(view, lit == ZNS_VIEW_PART_CLOSE,
      lit == ZNS_VIEW_PART_RESIZE, lit == ZNS_VIEW_PART_ASK,
      lit == ZNS_VIEW_PART_LOCK);
  if (shell == NULL || view->floating.chromeless) return;
  memset(&frame, 0, sizeof frame);  // they are compared byte by byte
  if (zns_overview_has(self)) {
    zns_overview_get_frame(self, &frame);
    zn_view_set_frame(view, &frame);
    return;
  }

  frame.restores = zns_frame_is_maximized(self);
  if (self->snap.where != ZNS_SNAP_NONE)
    frame.movable = zns_desktop_get_inner_edges(self);
  else if (!frame.restores && !zns_view_is_panel(self) &&
           !zn_view_has_fixed_size(view))
    frame.movable = WLR_EDGE_LEFT | WLR_EDGE_RIGHT | WLR_EDGE_TOP |
                    WLR_EDGE_BOTTOM;
  for (int i = 0; i < 3; i++) {
    enum zn_view_button button = shell->settings.buttons[i];
    if ((button == ZN_VIEW_BUTTON_MINIMIZE && zns_desktop_is_app(self) &&
            !zns_view_is_dialog(self)) ||
        (button == ZN_VIEW_BUTTON_MAXIMIZE && zns_frame_can_maximize(self)) ||
        button == ZN_VIEW_BUTTON_CLOSE)
      frame.buttons[i] = button;
  }
  if (self->hover_part == ZNS_VIEW_PART_MINIMIZE)
    frame.lit = ZN_VIEW_BUTTON_MINIMIZE;
  if (self->hover_part == ZNS_VIEW_PART_MAXIMIZE)
    frame.lit = ZN_VIEW_BUTTON_MAXIMIZE;
  frame.above = self->above;
  if (self->hover_part == ZNS_VIEW_PART_ABOVE)
    frame.lit = ZN_VIEW_BUTTON_ABOVE;
  if (self->resizing || self->hover_part == ZNS_VIEW_PART_RESIZE) {
    frame.edges = self->resizing ? self->resizing : self->hover_edges;
    frame.edge_at = self->hover_at;
  }

  if (zns_frame_shows_title(self)) {
    const char *title = view->impl->get_title ? view->impl->get_title(view)
                                              : NULL;
    snprintf(frame.title, sizeof frame.title, "%s", title ? title : "");
  }
  zn_view_set_frame(view, &frame);
}

static void
zns_frame_run_action(struct zns_view *self, enum zns_title_action action)
{
  struct zn_shell *shell = zn_server_get_singleton()->shell;
  switch (action) {
    case ZNS_TITLE_MAXIMIZE:
      if (self->zn_view->fullscreen.active)
        zns_home_set_theatre(&shell->home, self, false);
      else if (zns_frame_is_maximized(self))
        zns_desktop_snap(shell, self, ZNS_SNAP_NONE);
      else if (zns_frame_can_maximize(self))
        zns_desktop_snap(shell, self, ZNS_SNAP_MAXIMIZED);
      break;
    case ZNS_TITLE_MINIMIZE:
      zns_desktop_set_minimized(shell, zns_view_get_root(self), true);
      break;
    case ZNS_TITLE_LOWER:
      zns_desktop_lower(shell, self);
      break;
    case ZNS_TITLE_MENU: {
      char menu[32];
      snprintf(menu, sizeof menu, "window-menu:%lu", zns_view_get_id(self));
      zn_hook_run("shortcut", menu);
      break;
    }
    case ZNS_TITLE_NONE:
      break;
  }
}

void
zns_frame_press_button(struct zns_view *self)
{
  char id[32];
  switch (self->hover_part) {
    case ZNS_VIEW_PART_CLOSE:
      if (self->zn_view->impl->close) self->zn_view->impl->close(self->zn_view);
      break;
    case ZNS_VIEW_PART_MINIMIZE:
      zns_frame_run_action(self, ZNS_TITLE_MINIMIZE);
      break;
    case ZNS_VIEW_PART_MAXIMIZE:
      zns_frame_run_action(self, ZNS_TITLE_MAXIMIZE);
      break;
    case ZNS_VIEW_PART_ASK:  // asks Hermes about this window
      snprintf(id, sizeof id, "%lu", zns_view_get_id(self));
      zn_hook_run("window-ask", id);
      break;
    case ZNS_VIEW_PART_LOCK:  // pins the window, or frees it
      zns_view_set_locked(self, !self->zn_view->floating.locked);
      break;
    case ZNS_VIEW_PART_ABOVE:
      zns_desktop_set_above(
          zn_server_get_singleton()->shell, self, !self->above);
      break;
    default:
      break;
  }
}

void
zns_frame_press_content(struct zns_view *self, bool resize)
{
  if (!resize) {
    zns_frame_run_action(self, ZNS_TITLE_MENU);
    return;
  }
  struct zn_ray *ray = zn_server_get_singleton()->scene->ray;
  struct zn_view *view = self->zn_view;
  vec3 tip, back;
  mat4 inverse;
  zn_ray_get_tip(ray, tip);
  glm_mat4_inv(view->geometry.transform, inverse);
  glm_mat4_mulv3(inverse, tip, 1, back);
  // the outer thirds mean that side
  float x = back[0] / view->geometry.size[0];
  float y = -back[1] / view->geometry.size[1];
  uint32_t edges = 0;
  if (x < 1.f / 3.f) edges |= WLR_EDGE_LEFT;
  if (x > 2.f / 3.f) edges |= WLR_EDGE_RIGHT;
  if (y < 1.f / 3.f) edges |= WLR_EDGE_TOP;
  if (y > 2.f / 3.f) edges |= WLR_EDGE_BOTTOM;
  edges &= view->floating.frame.movable;
  if (edges && !view->floating.locked)
    zns_view_resize_ray_grab_start(ray, self, edges);
}

void
zns_frame_click_title(struct zns_view *self, uint32_t button)
{
  const struct zns_settings *settings =
      &zn_server_get_singleton()->shell->settings;
  zns_frame_run_action(self, button == BTN_MIDDLE  ? settings->middle_click
                             : button == BTN_RIGHT ? settings->right_click
                                                   : settings->double_click);
}

void
zns_frame_press_bar(struct zns_view *self, uint32_t button)
{
  struct zn_server *server = zn_server_get_singleton();
  if (button == BTN_MIDDLE) {
    zns_frame_click_title(self, button);
    return;
  }

  zn_scene_set_focused_view(server->scene, self->zn_view);
  if (button == BTN_RIGHT) {
    zns_frame_click_title(self, button);
  } else if (button == BTN_LEFT) {
    int64_t now = zn_server_now_msec();
    bool twice = now - self->bar_pressed_msec < DOUBLE_PRESS_MS;
    self->bar_pressed_msec = twice ? 0 : now;
    if (twice) {
      zns_frame_click_title(self, button);
    } else if (!self->zn_view->floating.locked) {
      zns_view_move_ray_grab_start(server->scene->ray, self);
    }
  }
}
