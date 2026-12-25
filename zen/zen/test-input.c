#include "zen/test-input.h"

#include <cglm/mat4.h>
#include <cglm/quat.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <zen-common.h>

#include "zen/server.h"
#include "zen/view.h"
#include "zen/xr-input.h"

// how often a headset sends (90 pictures a second)
#define SEND_INTERVAL_MSEC 11

#define HEAD 2  // in `poses`

/** Sends what the head and hands do now, as the headset does. */
static void
zn_test_input_send(struct zn_test_input *self)
{
  struct znr_xr_pose *sent[3] = {
      &self->state.hands[0].aim, &self->state.hands[1].aim, &self->state.head};
  for (int i = 0; i < 3; i++) {
    struct zn_test_pose *pose = &self->poses[i];
    float t = pose->msec > 0
                  ? (float)(zn_server_now_msec() - pose->start_msec) / pose->msec
                  : 1.f;
    if (t > 1.f) t = 1.f;
    for (int k = 0; k < 5; k++)
      pose->now[k] = pose->from[k] + (pose->to[k] - pose->from[k]) * t;
    memcpy(sent[i]->position, pose->now, sizeof sent[i]->position);
    versor yaw, pitch, orientation;
    glm_quatv(yaw, -pose->now[3], (vec3){0, 1, 0});
    glm_quatv(pitch, pose->now[4], (vec3){1, 0, 0});
    glm_quat_mul(yaw, pitch, orientation);
    memcpy(sent[i]->orientation, orientation, sizeof sent[i]->orientation);
  }
  self->state.sequence++;

  struct wl_listener *listener =
      &zn_server_get_singleton()->xr_input->xr_input_listener;
  listener->notify(listener, &self->state);
  wl_event_source_timer_update(self->timer, SEND_INTERVAL_MSEC);
}

static int
zn_test_input_handle_timer(void *data)
{
  zn_test_input_send(data);
  return 0;
}

static void
zn_test_pose_go(struct zn_test_pose *self, const float to[5], int msec)
{
  memcpy(self->from, self->now, sizeof self->from);
  memcpy(self->to, to, sizeof self->to);
  self->start_msec = zn_server_now_msec();
  self->msec = msec;
}

/** Aims at a spot on the window: meters from its top-left corner, y down. */
static void
zn_test_pose_aim(
    struct zn_test_pose *self, struct zn_view *view, vec2 spot, int msec)
{
  float middle = view->geometry.size[0] / 2.f;
  float radius = zn_view_get_curve_radius(view);
  vec3 point = {spot[0], -spot[1], 0};
  if (radius > 0) {  // the window is bent (zna/shaders/view.vert)
    float angle = (spot[0] - middle) / radius;
    point[0] = middle + radius * sinf(angle);
    point[2] = radius * (1.f - cosf(angle));
  }
  glm_mat4_mulv3(view->geometry.transform, point, 1, point);

  float to[5];
  memcpy(to, self->to, sizeof to);
  vec3 way;
  glm_vec3_sub(point, to, way);
  // the short way round
  to[3] += remainderf(atan2f(way[0], -way[2]) - to[3], 2 * GLM_PIf);
  to[4] = atan2f(way[1], hypotf(way[0], way[2]));
  zn_test_pose_go(self, to, msec);
}

/** The frame's parts, by name, and where in their box to aim (a share of it). */
static const struct {
  const char *name;
  size_t box;
  float share;
} parts[] = {
    {"bar", offsetof(struct zn_view_floating_layout, bar), .5f},
    {"close", offsetof(struct zn_view_floating_layout, close), .5f},
    {"ask", offsetof(struct zn_view_floating_layout, ask), .5f},
    {"lock", offsetof(struct zn_view_floating_layout, lock), .5f},
    {"minimize", offsetof(struct zn_view_floating_layout, minimize), .5f},
    {"maximize", offsetof(struct zn_view_floating_layout, maximize), .5f},
    {"above", offsetof(struct zn_view_floating_layout, above), .5f},
    // the arc outside the window's corner
    {"resize", offsetof(struct zn_view_floating_layout, resize), .9f},
};

static bool
zn_test_find_part(struct zn_view *view, const char *name, vec2 spot)
{
  struct zn_view_floating_layout layout;
  zn_view_get_floating_layout(view, &layout);
  for (size_t i = 0; i < sizeof parts / sizeof parts[0]; i++) {
    if (strcmp(name, parts[i].name) != 0) continue;
    float *box = (float *)((char *)&layout + parts[i].box);
    if (box[2] <= box[0]) return false;  // this window has none
    spot[0] = box[0] + (box[2] - box[0]) * parts[i].share;
    spot[1] = box[1] + (box[3] - box[1]) * parts[i].share;
    return true;
  }
  return false;
}

static bool
zn_test_pose_run(struct zn_test_pose *self, const char *word, const char *rest)
{
  unsigned long id;
  float to[5], x, y;
  char part[16];
  int msec = 0;

  if (strcmp(word, "pose") == 0) {
    if (sscanf(rest, "%f %f %f %f %f %d", &to[0], &to[1], &to[2], &to[3],
            &to[4], &msec) < 5)
      return false;
    to[3] = glm_rad(to[3]);
    to[4] = glm_rad(to[4]);
    zn_test_pose_go(self, to, msec);
    return true;
  }
  if (strcmp(word, "turn") == 0) {
    if (sscanf(rest, "%f %f %d", &x, &y, &msec) < 2) return false;
    memcpy(to, self->to, sizeof to);
    to[3] += glm_rad(x);
    to[4] += glm_rad(y);
    zn_test_pose_go(self, to, msec);
    return true;
  }

  if (sscanf(rest, "%lu", &id) != 1) return false;
  struct zn_view *view =
      zn_shell_find_view(zn_server_get_singleton()->shell, id);
  if (view == NULL || !view->floating.placed) return false;
  vec2 spot;
  if (strcmp(word, "at") == 0 &&
      sscanf(rest, "%*u %f %f %d", &x, &y, &msec) >= 2) {
    struct wlr_box content;
    view->impl->get_window_geom(view, &content);
    spot[0] = (content.x + x) / view->floating.pixel_per_meter;
    spot[1] = (content.y + y) / view->floating.pixel_per_meter;
  } else if (strcmp(word, "on") != 0 ||
             sscanf(rest, "%*u %15s %d", part, &msec) < 1 ||
             !zn_test_find_part(view, part, spot)) {
    return false;
  }
  zn_test_pose_aim(self, view, spot, msec);
  return true;
}

static bool
zn_test_input_run_hand(
    struct zn_test_input *self, int i, const char *word, const char *rest)
{
  static const char *const buttons[] = {"a", "b", "x", "y", "menu", "stick"};
  struct znr_xr_pointer *hand = &self->state.hands[i];
  char name[16];
  int down;

  if (strcmp(word, "off") == 0) {
    hand->active = false;
    return true;
  }
  if (!hand->active) {  // seen for a moment before it does anything
    hand->active = true;
    hand->source = ZNR_XR_POINTER_SOURCE_CONTROLLER;
    zn_test_input_send(self);
  }

  if (strcmp(word, "controller") == 0) {
    hand->source = ZNR_XR_POINTER_SOURCE_CONTROLLER;
    return true;
  }
  if (strcmp(word, "hand") == 0) {
    hand->source = ZNR_XR_POINTER_SOURCE_HAND;
    return true;
  }
  if (strcmp(word, "trigger") == 0)
    return sscanf(rest, "%f", &hand->select) == 1;
  if (strcmp(word, "grip") == 0) return sscanf(rest, "%f", &hand->squeeze) == 1;
  if (strcmp(word, "stick") == 0)
    return sscanf(rest, "%f %f", &hand->thumbstick[0], &hand->thumbstick[1]) ==
           2;
  if (strcmp(word, "button") == 0 && sscanf(rest, "%15s %d", name, &down) == 2) {
    for (int k = 0; k < 6; k++) {  // in the order of enum znr_xr_button
      if (strcmp(name, buttons[k]) != 0) continue;
      hand->buttons = down ? hand->buttons | (1u << k)
                           : hand->buttons & ~(1u << k);
      return true;
    }
  }
  return zn_test_pose_run(&self->poses[i], word, rest);
}

void
zn_test_input_run(struct zn_test_input *self, const char *line)
{
  char who[8] = "", word[16] = "";
  int start = 0;
  sscanf(line, "%7s %15s %n", who, word, &start);
  const char *rest = line + start;

  bool done = false;
  if (strcmp(who, "head") == 0) {
    done = zn_test_pose_run(&self->poses[HEAD], word, rest);
    if (done) self->state.head_valid = true;
  } else if (strcmp(who, "left") == 0 || strcmp(who, "right") == 0) {
    done = zn_test_input_run_hand(self, who[0] == 'r', word, rest);
  }
  if (!done) zn_warn("Made-up controllers: can't do \"%.80s\"", line);
  zn_test_input_send(self);  // at once: the next word may already let go
}

struct zn_test_input *
zn_test_input_create(void)
{
  struct zn_test_input *self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    return NULL;
  }
  self->timer = wl_event_loop_add_timer(
      zn_server_get_singleton()->loop, zn_test_input_handle_timer, self);

  // someone sitting, facing -z, hands in front of the chest
  static const float start[3][5] = {
      {-.2f, .95f, -.3f}, {.2f, .95f, -.3f}, {0, 1.2f, 0}};
  for (int i = 0; i < 3; i++) zn_test_pose_go(&self->poses[i], start[i], 0);
  return self;
}

void
zn_test_input_destroy(struct zn_test_input *self)
{
  wl_event_source_remove(self->timer);
  free(self);
}
