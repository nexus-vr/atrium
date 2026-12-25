#include "zns/panels.h"

#include <cglm/quat.h>
#include <cglm/vec3.h>
#include <math.h>
#include <string.h>
#include <zen-common.h>

#include "zen/screen/xwayland.h"
#include "zen/server.h"
#include "zen/shell/shell.h"
#include "zen/xr-input.h"
#include "zns/home.h"
#include "zns/shell.h"
#include "zns/view.h"

#define DEGREES (GLM_PIf / 180.f)

// Under the window you type in, and under the bar if that is in between:
// far enough from the hands to be pointed at.
#define UNDER_DISTANCE 0.9f  // meters
#define UNDER_PIXEL_PER_METER 1450.f  // 870 pixels: 60 cm
#define UNDER_GAP (1.2f * DEGREES)
#define UNDER_LOWEST (-48.f * DEGREES)  // no lower than that, but in front...
#define UNDER_NEAR 0.62f                // ... of the bar and the window

// Near the middle of the view: a notification's lower edge, and under it the
// upper edge of the volume and the like.
#define GAZE_DISTANCE 1.f
#define GAZE_PIXEL_PER_METER 1210.f  // looks as big as in a window
#define GAZE_LOWER_EDGE (-11.f * DEGREES)
#define GAZE_LOW_UPPER_EDGE (-13.f * DEGREES)
#define GAZE_ABOVE_GAP (1.5f * DEGREES)  // over a question it would cover
#define GAZE_NEARER 0.06f                // than a window that is in front of it
#define GAZE_NEAREST 0.35f
#define GAZE_FOLLOW_ANGLE (20.f * DEGREES)  // looked away this far: it comes
#define GAZE_FOLLOW_DISTANCE 0.3f

// The desk hangs on the wall behind the windows, as big as text in a window
// looks; in an empty room it comes nearer.
#define BACK_DISTANCE 2.2f
#define BACK_PIXEL_PER_METER 550.f
#define BACK_FORWARD_DISTANCE 1.5f
#define BACK_FORWARD_PIXEL_PER_METER 680.f

#define KEEP_UP_MS 380

enum zns_panel_keyboard {
  NEVER,    // it types into, or shows something over, another window
  CLICKED,  // not when it opens
  AT_ONCE,
};

/**
 * Atrium's own windows and the system's questions, by the name they give
 * themselves. An ordinary window isn't listed.
 */
static const struct {
  const char *app_id;
  enum zns_panel_place place;
  enum zns_panel_keyboard keyboard;
  bool bare;  // nothing around it: no move bar, no buttons
} panels[] = {
    // boxes: rename, log out, new workspace
    {"dev.atrium.Shell", ZNS_PANEL_FRONT, AT_ONCE, false},
    // emoji and symbols
    {"dev.atrium.Emoji", ZNS_PANEL_FRONT, AT_ONCE, false},
    // "What do you want to share?"
    {"dev.atrium.Share", ZNS_PANEL_FRONT, AT_ONCE, false},
    // the first-time tour
    {"dev.atrium.Guide", ZNS_PANEL_FRONT, AT_ONCE, false},
    // the keyring asks for its password
    {"gcr-prompter", ZNS_PANEL_FRONT, AT_ONCE, false},
    // the on-screen keyboard
    {"dev.atrium.Keyboard", ZNS_PANEL_UNDER, NEVER, false},
    // a notification
    {"dev.atrium.Toast", ZNS_PANEL_GAZE, NEVER, true},
    // volume and the like
    {"dev.atrium.Osd", ZNS_PANEL_GAZE_LOW, NEVER, true},
    // the files on the desk
    {"dev.atrium.Desk", ZNS_PANEL_BACK, CLICKED, true},
};

/** Its line above; -1: an ordinary window. */
static int
zns_panels_find(struct zn_view *view)
{
  const char *app_id =
      view->impl->get_app_id ? view->impl->get_app_id(view) : NULL;
  if (app_id == NULL) return -1;
  for (size_t i = 0; i < sizeof panels / sizeof panels[0]; i++) {
    if (strcmp(app_id, panels[i].app_id) == 0) return i;
  }
  return -1;
}

enum zns_panel_place
zns_view_get_panel_place(struct zns_view *self)
{
  int i = zns_panels_find(self->zn_view);
  return i < 0 ? ZNS_PANEL_NONE : panels[i].place;
}

bool
zns_view_is_panel(struct zns_view *self)
{
  return zns_view_get_panel_place(self) != ZNS_PANEL_NONE;
}

bool
zns_view_goes_with_you(struct zns_view *self)
{
  enum zns_panel_place place = zns_view_get_panel_place(self);
  return place == ZNS_PANEL_UNDER || place == ZNS_PANEL_GAZE ||
         place == ZNS_PANEL_GAZE_LOW;
}

bool
zns_view_takes_keyboard(struct zns_view *self)
{
  return zn_shell_takes_keyboard(self->zn_view);
}

bool
zn_shell_takes_keyboard(struct zn_view *view)
{
  int i = zns_panels_find(view);
  return i < 0 ? zn_xwayland_view_takes_keyboard(view)
               : panels[i].keyboard != NEVER;
}

bool
zn_shell_focuses_new_view(struct zn_view *view)
{
  int i = zns_panels_find(view);
  if (i >= 0) return panels[i].keyboard == AT_ONCE;
  if (zns_home_is_bar(view)) return false;  // at login, or started again
  return zns_home_is_launcher(view) || zns_home_is_assistant(view) ||
         (zn_xwayland_view_wants_focus(view) &&
             !zns_focus_waits(zn_server_get_singleton()->shell, view));
}

void
zns_panels_handle_new_view(struct zns_view *view)
{
  int i = zns_panels_find(view->zn_view);
  if (i < 0) return;
  view->zn_view->floating.chromeless = panels[i].bare;
  view->zn_view->floating.no_ask = true;
}

/** The highest spot of the bar with what stands on it, and the lowest one of
 * the bar: angles from the eyes. False if it is up high, or there is none. */
static bool
zns_panels_get_bar(struct zn_shell *shell, vec3 eyes, float *top, float *bottom)
{
  float below;
  if (!zns_view_bar_limits(eyes, top, &below) || !isfinite(*top)) return false;
  *bottom = zns_home_bar_get_elevation(&shell->home) - ZNS_BAR_HALF_ANGLE;
  struct zns_view *view;
  wl_list_for_each (view, &shell->view_list, link) {
    if (!zns_home_is_docked(view) || !view->zn_view->floating.placed) continue;
    vec3 to;
    glm_vec3_sub(view->zn_view->floating.center, eyes, to);
    *top = fmaxf(*top, atan2f(to[1] + view->zn_view->floating.size[1] / 2.f,
                           hypotf(to[0], to[2])));
  }
  return true;
}

/** Meters to the nearest window behind these 5 spots of a panel. */
static float
zns_panels_get_room(struct zn_shell *shell, vec3 eyes, vec3 center,
    versor rotation, float width, float height)
{
  float room = INFINITY, distance;
  for (int i = 0; i < 5; i++) {
    vec3 way = {i ? (i % 2 ? .5f : -.5f) * width : 0,
        i ? (i > 2 ? .5f : -.5f) * height : 0, 0};
    glm_quat_rotatev(rotation, way, way);
    glm_vec3_add(center, way, way);
    glm_vec3_sub(way, eyes, way);
    glm_vec3_normalize(way);
    struct zns_view *view;
    wl_list_for_each (view, &shell->view_list, link) {
      enum zns_panel_place place = zns_view_get_panel_place(view);
      if (place == ZNS_PANEL_GAZE || place == ZNS_PANEL_GAZE_LOW ||
          zn_view_is_absent(view->zn_view) ||
          !zns_view_is_hit(view, eyes, way, &distance))
        continue;
      room = fminf(room, distance);
    }
  }
  return room;
}

/** The lowest place of a notification's middle that leaves the questions in front
 * of you free, so that it takes no press meant for their buttons. */
static float
zns_panels_get_above(struct zn_shell *shell, vec3 eyes, float yaw,
    float elevation, float half_width, float half)
{
  struct zns_view *view;
  wl_list_for_each (view, &shell->view_list, link) {
    struct zn_view *box = view->zn_view;
    if (zns_view_get_panel_place(view) != ZNS_PANEL_FRONT ||
        !box->floating.placed || zn_view_is_absent(box))
      continue;
    vec3 to;
    glm_vec3_sub(box->floating.center, eyes, to);
    float far = hypotf(to[0], to[2]);
    float aside = remainderf(atan2f(-to[0], -to[2]) - yaw, 2.f * GLM_PIf);
    float top = atan2f(to[1] + box->floating.size[1] / 2.f, far);
    float bottom = atan2f(to[1] - box->floating.size[1] / 2.f, far);
    if (fabsf(aside) < half_width + atanf(box->floating.size[0] / 2.f / far) &&
        elevation + half > bottom && elevation - half < top + GAZE_ABOVE_GAP)
      elevation = top + GAZE_ABOVE_GAP + half;
  }
  return elevation;
}

/** Where a panel belongs, by what it was placed for (zns_view::panel). */
static float
zns_panels_get_pose(struct zn_shell *shell, struct zns_view *self,
    enum zns_panel_place place, vec3 center, versor rotation)
{
  float *eyes = self->panel.eyes, *aim = self->panel.aim;
  struct wlr_fbox fbox;
  zn_view_get_surface_fbox(self->zn_view, &fbox);

  if (place == ZNS_PANEL_BACK) {
    vec3 way;
    glm_vec3_sub(aim, eyes, way);
    float yaw = atan2f(-way[0], -way[2]);
    zns_home_get_pose_around(eyes, yaw, 0,
        self->panel.forward ? BACK_FORWARD_DISTANCE : BACK_DISTANCE, center,
        rotation);
    return self->panel.forward ? BACK_FORWARD_PIXEL_PER_METER
                               : BACK_PIXEL_PER_METER;
  }

  if (place == ZNS_PANEL_UNDER) {
    vec3 way;
    glm_vec3_sub(aim, eyes, way);
    float distance = UNDER_DISTANCE;
    float half = atanf(
        (float)fbox.height / UNDER_PIXEL_PER_METER / 2.f / UNDER_DISTANCE);
    float top = atan2f(way[1], hypotf(way[0], way[2])) - UNDER_GAP;
    float bar_top, bar_bottom;
    if (zns_panels_get_bar(shell, eyes, &bar_top, &bar_bottom) &&
        top > bar_bottom - UNDER_GAP && top - 2 * half < bar_top)
      top = bar_bottom - UNDER_GAP;
    float elevation = top - half;
    if (elevation < UNDER_LOWEST) {
      elevation = UNDER_LOWEST;
      distance = UNDER_NEAR;
    }
    zns_home_get_pose_around(eyes, atan2f(-way[0], -way[2]), elevation,
        distance, center, rotation);
    return UNDER_PIXEL_PER_METER * UNDER_DISTANCE / distance;
  }

  float width = fbox.width / GAZE_PIXEL_PER_METER;
  float height = fbox.height / GAZE_PIXEL_PER_METER;
  float half = atanf(height / 2.f / GAZE_DISTANCE);
  float yaw = atan2f(-aim[0], -aim[2]);
  float elevation = asinf(glm_clamp(aim[1], -1.f, 1.f)) +
                    (place == ZNS_PANEL_GAZE ? GAZE_LOWER_EDGE + half
                                             : GAZE_LOW_UPPER_EDGE - half);
  if (place == ZNS_PANEL_GAZE) {
    // (not while you point at it: it would leave the ray)
    if (shell->ray_focus != self->node || !self->zn_view->floating.placed)
      self->panel.raise = zns_panels_get_above(shell, eyes, yaw, elevation,
                              atanf(width / 2.f / GAZE_DISTANCE), half) -
                          elevation;
    elevation += self->panel.raise;
  }
  elevation = glm_clamp(elevation, -60.f * DEGREES, 50.f * DEGREES);
  zns_home_get_pose_around(
      eyes, yaw, elevation, GAZE_DISTANCE, center, rotation);
  float distance = zns_panels_get_room(
                       shell, eyes, center, rotation, width, height) -
                   GAZE_NEARER;
  if (distance >= GAZE_DISTANCE) return GAZE_PIXEL_PER_METER;
  if (distance < GAZE_NEAREST) distance = GAZE_NEAREST;
  zns_home_get_pose_around(eyes, yaw, elevation, distance, center, rotation);
  return GAZE_PIXEL_PER_METER * GAZE_DISTANCE / distance;
}

/** The window you type in: the lower edge of its controls. */
static bool
zns_panels_get_edge(struct zn_view *window, vec3 edge)
{
  if (window == NULL || !window->floating.placed) return false;
  struct zn_view_floating_layout layout;
  zn_view_get_floating_layout(window, &layout);
  float bottom = fmaxf(layout.panel[3], fmaxf(layout.bar[3], layout.close[3]));
  glm_mat4_mulv3(window->geometry.transform,
      (vec3){window->geometry.size[0] / 2.f, -bottom, 0}, 1, edge);
  return true;
}

enum zns_panels_step { STAY, GO, GLIDE };

/** Whether what it was placed for has changed. */
static enum zns_panels_step
zns_panels_look(
    struct zn_shell *shell, struct zns_view *self, enum zns_panel_place place)
{
  struct zn_server *server = zn_server_get_singleton();
  bool fresh = !self->zn_view->floating.placed;
  vec3 eyes, forward;
  zns_home_get_viewer(eyes, forward);

  if (place == ZNS_PANEL_UNDER) {
    struct zn_view *window = server->scene->focused_view;
    float bar = zns_home_bar_get_elevation(&shell->home);
    vec3 edge;
    if (!zns_panels_get_edge(window, edge)) {
      if (!fresh) return STAY;
      glm_vec3_copy(eyes, edge);  // none: low in front of you
      glm_vec3_muladds(forward, UNDER_DISTANCE, edge);
      edge[1] -= UNDER_DISTANCE * tanf(20.f * DEGREES);
      window = NULL;
    }
    bool other = window != self->panel.window;
    if (!fresh && !other && glm_vec3_distance(edge, self->panel.aim) < 0.001f &&
        fabsf(bar - self->panel.bar) < 0.1f * DEGREES)
      return STAY;
    glm_vec3_copy(eyes, self->panel.eyes);
    glm_vec3_copy(edge, self->panel.aim);
    self->panel.window = window;
    self->panel.bar = bar;
    return fresh || !other ? GO : GLIDE;
  }

  if (place == ZNS_PANEL_BACK) {
    bool empty = true;
    struct zns_view *view;
    wl_list_for_each (view, &shell->view_list, link) {
      if (zns_desktop_is_app(view) && view->zn_view->floating.placed &&
          !zn_view_is_absent(view->zn_view))
        empty = false;
    }
    if (fresh) {
      glm_vec3_copy(eyes, self->panel.eyes);
      glm_vec3_add(eyes, forward, self->panel.aim);
    } else if (self->panel.forward == empty) {
      return STAY;
    }
    self->panel.forward = empty;
    return fresh ? GO : GLIDE;
  }

  // near the gaze
  versor rotation;
  if (zn_xr_input_get_head_pose(server->xr_input, eyes, rotation))
    glm_quat_rotatev(rotation, (vec3){0, 0, -1}, forward);
  if (hypotf(forward[0], forward[2]) < 0.35f && !fresh) return STAY;
  bool pointed = shell->ray_focus == self->node;  // about to be clicked
  if (!fresh &&
      (pointed ||
          (glm_vec3_angle(forward, self->panel.aim) < GAZE_FOLLOW_ANGLE &&
              glm_vec3_distance(eyes, self->panel.eyes) <
                  GAZE_FOLLOW_DISTANCE)))
    return STAY;
  glm_vec3_copy(eyes, self->panel.eyes);
  glm_vec3_copy(forward, self->panel.aim);
  return fresh ? GO : GLIDE;
}

static void
zns_panels_keep_up(
    struct zn_shell *shell, struct zns_view *self, enum zns_panel_place place)
{
  struct zn_view *view = self->zn_view;
  enum zns_panels_step step = zns_panels_look(shell, self, place);
  if (step == STAY && self->animation.active) return;  // on its way

  vec3 center;
  versor rotation;
  float ppm = zns_panels_get_pose(shell, self, place, center, rotation);
  if (step == STAY &&  // its own size may have changed, or what's in front
      glm_vec3_distance(center, view->floating.center) < 0.002f &&
      fabsf(ppm / view->floating.pixel_per_meter - 1.f) < 0.002f)
    return;
  // (up over a question that has come, or back)
  if (step == STAY && place == ZNS_PANEL_GAZE &&
      glm_vec3_distance(center, view->floating.center) > 0.08f)
    step = GLIDE;
  if (step == GLIDE) {
    zns_home_animate_pose(
        &shell->home, self, center, rotation, ppm, KEEP_UP_MS);
    return;
  }
  zns_home_release_view(self);
  zn_view_set_floating_pose(view, center, rotation, ppm);
  zn_view_commit_appearance(view);
}

bool
zns_panels_place(struct zn_shell *shell, struct zns_view *view)
{
  enum zns_panel_place place = zns_view_get_panel_place(view);
  if (place == ZNS_PANEL_NONE || place == ZNS_PANEL_FRONT) return false;
  if (!view->panel.moved) zns_panels_keep_up(shell, view, place);
  return true;
}

void
zns_panels_follow(struct zn_shell *shell)
{
  struct zns_view *view;
  wl_list_for_each (view, &shell->view_list, link) {
    struct zn_view *zn_view = view->zn_view;
    if (!zn_view->floating.placed || zn_view->floating.locked ||
        zn_view->floating.concealed || view->held || view->pushed)
      continue;
    zns_panels_place(shell, view);
  }
}
