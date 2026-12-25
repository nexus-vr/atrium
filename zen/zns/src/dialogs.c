#include "zns/dialogs.h"

#include <cglm/quat.h>
#include <cglm/vec3.h>
#include <math.h>
#include <sys/param.h>
#include <zen-common.h>

#include "zen/protocols/windows.h"
#include "zen/server.h"
#include "zen/shell/shell.h"
#include "zns/home.h"
#include "zns/shell.h"
#include "zns/view.h"

#define DIALOG_NEARER 0.08f  // meters in front of its window
#define DIALOG_DEPTH 8       // dialogs of dialogs (an app may make a ring)

struct zns_view *
zns_view_get_parent(struct zns_view *self)
{
  struct zn_server *server = zn_server_get_singleton();
  struct zn_view *view = self->zn_view;
  if (self->dialog.of) return self->dialog.of;
  struct wlr_surface *surface =
      view->impl->get_parent ? view->impl->get_parent(view) : NULL;
  if (surface == NULL || server->shell == NULL) return NULL;
  struct zns_view *other;
  wl_list_for_each (other, &server->shell->view_list, link) {
    if (other != self && other->zn_view->surface == surface) return other;
  }
  return NULL;
}

struct zns_view *
zns_view_get_root(struct zns_view *self)
{
  struct zns_view *parent;
  for (int i = 0; i < DIALOG_DEPTH; i++) {
    if ((parent = zns_view_get_parent(self)) == NULL) break;
    self = parent;
  }
  return self;
}

bool
zns_view_is_dialog(struct zns_view *self)
{
  return zns_view_is_panel(self) || zns_view_get_parent(self) != NULL;
}

bool
zns_view_is_dialog_of(struct zns_view *self, struct zns_view *window)
{
  for (int i = 0; i < DIALOG_DEPTH && self; i++) {
    self = zns_view_get_parent(self);
    if (self == window) return true;
  }
  return false;
}

struct zns_view *
zns_dialogs_get_modal(struct zns_view *window)
{
  struct zns_view *view;  // newest first: a dialog's own dialog before it
  wl_list_for_each (view, &zn_server_get_singleton()->shell->view_list, link) {
    if (!zn_view_is_absent(view->zn_view) && zn_view_is_modal(view->zn_view) &&
        zns_view_is_dialog_of(view, window))
      return view;
  }
  return NULL;
}

/** In front of the middle of its window, and of its other dialogs. */
static void
zns_dialogs_attach(struct zns_view *self, struct zns_view *window)
{
  struct zn_view *below = window->zn_view;
  float nearer = DIALOG_NEARER;
  struct zns_view *other;
  wl_list_for_each (other, &zn_server_get_singleton()->shell->view_list, link) {
    if (other != self && other->dialog.window == below &&
        !zn_view_is_absent(other->zn_view))
      nearer += DIALOG_NEARER / 2.f;
  }

  struct wlr_fbox mine, its;
  zn_view_get_surface_fbox(self->zn_view, &mine);
  zn_view_get_surface_fbox(below, &its);
  self->dialog.window = below;
  self->dialog.offset[0] = 0;
  // a taller one reaches higher, not lower: the bar is there
  self->dialog.offset[1] = fmax(0, (mine.height - its.height) / 2);
  self->dialog.offset[2] = nearer * below->floating.pixel_per_meter;
  glm_quat_identity(self->dialog.turn);
  self->dialog.scale = 1.f;
}

/** To where it belongs in front of its window. */
static void
zns_dialogs_ride(struct zns_view *self, struct zns_view *window)
{
  struct zn_view *view = self->zn_view, *below = window->zn_view;
  float ppm = below->floating.pixel_per_meter;
  if (self->dialog.window != below) zns_dialogs_attach(self, window);

  vec3 center;
  versor rotation;
  glm_vec3_scale(self->dialog.offset, 1.f / ppm, center);
  if (window->overview.in) center[0] = center[1] = 0;  // within its picture
  glm_quat_rotatev(below->floating.rotation, center, center);
  glm_vec3_add(below->floating.center, center, center);
  glm_quat_mul(below->floating.rotation, self->dialog.turn, rotation);
  ppm *= self->dialog.scale;
  if (view->floating.placed &&
      glm_vec3_distance(center, view->floating.center) < 0.0005f &&
      fabsf(view->floating.pixel_per_meter / ppm - 1.f) < 0.0005f &&
      1.f - fabsf(glm_quat_dot(rotation, view->floating.rotation)) < 1e-6f)
    return;
  zns_home_release_view(self);
  zn_view_set_floating_pose(view, center, rotation, ppm);
  zn_view_commit_appearance(view);
}

bool
zns_dialogs_place(struct zns_view *self)
{
  struct zns_view *window = zns_view_get_parent(self);
  if (window == NULL || !window->zn_view->floating.placed ||
      zn_view_is_absent(window->zn_view))
    return false;
  self->dialog.window = NULL;
  zns_dialogs_ride(self, window);
  return true;
}

void
zns_dialogs_follow(struct zn_shell *shell)
{
  struct zns_view *view;
  // oldest first: a window before its dialogs
  wl_list_for_each_reverse (view, &shell->view_list, link) {
    struct zns_view *window = zns_view_get_parent(view);
    struct zn_view *zn_view = view->zn_view;
    if (window == NULL || !window->zn_view->floating.placed ||
        !zn_view->floating.placed || zn_view->floating.locked ||
        zn_view->fullscreen.active || view->held ||
        view->snap.where != ZNS_SNAP_NONE)
      continue;
    zns_dialogs_ride(view, window);
  }
}

void
zns_dialogs_set_window(struct zns_view *self, struct zns_view *window)
{
  if (window == self || (window && zns_view_is_dialog_of(window, self)))
    return;  // round in circles
  self->dialog.of = window;
  if (window == NULL) return;
  self->sticky = window->sticky;
  self->workspace = window->workspace;
}

void
zns_dialogs_handle_moved(struct zns_view *self)
{
  struct zns_view *window = zns_view_get_parent(self);
  if (window == NULL || !window->zn_view->floating.placed) return;
  struct zn_view *view = self->zn_view, *below = window->zn_view;
  versor back;
  glm_quat_inv(below->floating.rotation, back);
  glm_vec3_sub(view->floating.center, below->floating.center,
      self->dialog.offset);
  glm_quat_rotatev(back, self->dialog.offset, self->dialog.offset);
  glm_vec3_scale(self->dialog.offset, below->floating.pixel_per_meter,
      self->dialog.offset);
  glm_quat_mul(back, view->floating.rotation, self->dialog.turn);
  self->dialog.scale =
      view->floating.pixel_per_meter / below->floating.pixel_per_meter;
  self->dialog.window = below;
}

struct zn_view *
zn_shell_choose_focus(struct zn_shell *shell, struct zn_view *view)
{
  if (!zn_shell_takes_keyboard(view)) return NULL;
  struct zns_view *window, *modal;
  wl_list_for_each (window, &shell->view_list, link) {
    if (window->zn_view == view && (modal = zns_dialogs_get_modal(window)))
      return modal->zn_view;
  }
  return view;
}

void
zns_dialogs_forget(struct zn_shell *shell, struct zns_view *window)
{
  // closed: it was used until now, so its window gets the keyboard
  struct zns_view *view, *parent = zns_view_get_parent(window);
  if (parent) {
    parent->focused_at = MAX(parent->focused_at, window->focused_at);
    parent->raised_at = MAX(parent->raised_at, window->raised_at);
  }
  wl_list_for_each (view, &shell->view_list, link) {
    if (view->dialog.of == window) view->dialog.of = NULL;
    if (view->dialog.window == window->zn_view) view->dialog.window = NULL;
  }
}
