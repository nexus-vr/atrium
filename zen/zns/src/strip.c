#include "zns/strip.h"

#include <cairo.h>
#include <cglm/affine.h>
#include <cglm/quat.h>
#include <cglm/vec3.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <zen-common.h>

#include "zen/appearance/frame.h"
#include "zen/server.h"
#include "zns/app-info.h"
#include "zns/node.h"
#include "zns/overview.h"
#include "zns/shell.h"
#include "zns/view.h"

#define FRAME_WIDTH 0.21f  // meters, if there is room for all
#define FRAME_GAP 0.03f    // the ray finds no hole between them
#define DENSITY 0.96f

// what is drawn on a frame, in pixels
#define SCALE 1900.f  // to a meter
#define ICON_GAP 12
#define ICONS_ACROSS 4
#define ICONS_MAX (2 * ICONS_ACROSS)
#define NUMBER_SIZE 28
#define PILL_SIZE 42  // around the number of the current one
#define PILL_AT 14

/* --- what they show ------------------------------------------------------- */

/** The apps that have a window there, in the order they came. */
static int
zns_strip_collect(
    struct zn_shell *shell, int workspace, const char *apps[ICONS_MAX])
{
  int count = 0;
  struct zns_view *view;
  wl_list_for_each_reverse (view, &shell->view_list, link) {
    if (!zns_desktop_is_app(view) || zns_view_get_parent(view) != NULL ||
        !(view->sticky || view->workspace == workspace) || count == ICONS_MAX)
      continue;
    const char *app = zns_view_get_app_id(view);
    bool known = false;
    for (int i = 0; i < count; i++) known |= strcmp(apps[i], app) == 0;
    if (!known) apps[count++] = app;
  }
  return count;
}

/** An app's icon, or its first letter. */
static void
zns_strip_draw_app(cairo_t *cr, const char *app, double x, double y)
{
  const struct zns_app_info *info = zns_app_info_get(app);
  if (info->icon) {
    cairo_set_source_surface(cr, info->icon, x, y);
    cairo_paint(cr);
    return;
  }
  char letter[8] = "";
  snprintf(letter, sizeof letter, "%.1s", info->name ? info->name : app);
  if (letter[0] >= 'a' && letter[0] <= 'z') letter[0] -= 'a' - 'A';
  cairo_set_source_rgb(cr, 0.4, 0.4, 0.4);
  zn_cairo_draw_rounded_rectangle(
      cr, x, y, ZNS_APP_ICON_PIXELS, ZNS_APP_ICON_PIXELS, 14);
  cairo_fill(cr);
  cairo_set_source_rgb(cr, 0.98, 0.98, 0.98);
  cairo_set_font_size(cr, ZNS_APP_ICON_PIXELS * 0.6);
  zn_cairo_draw_text(cr, letter, x + ZNS_APP_ICON_PIXELS / 2.0,
      y + ZNS_APP_ICON_PIXELS / 2.0, ZN_CAIRO_ANCHOR_CENTER,
      ZN_CAIRO_ANCHOR_CENTER);
}

static cairo_surface_t *
zns_strip_draw(
    int workspace, bool current, const char *apps[], int count, bool light)
{
  int width = FRAME_WIDTH * SCALE, height = ZNS_STRIP_HEIGHT * SCALE;
  cairo_surface_t *surface =
      cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
  cairo_t *cr = cairo_create(surface);
  double ground = light ? 0.86 : 0.155, ink = light ? 0.09 : 0.9;
  cairo_set_source_rgb(cr, ground, ground, ground);
  cairo_paint(cr);

  char number[16];
  snprintf(number, sizeof number, "%d", workspace + 1);
  cairo_set_source_rgb(cr, ink, ink, ink);
  if (current) {
    zn_cairo_draw_rounded_rectangle(
        cr, PILL_AT, PILL_AT, PILL_SIZE, PILL_SIZE, PILL_SIZE / 2.0);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, ground, ground, ground);
  }
  cairo_select_font_face(
      cr, "Geist", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
  cairo_set_font_size(cr, NUMBER_SIZE);
  zn_cairo_draw_text(cr, number, PILL_AT + PILL_SIZE / 2.0,
      PILL_AT + PILL_SIZE / 2.0, ZN_CAIRO_ANCHOR_CENTER,
      ZN_CAIRO_ANCHOR_CENTER);

  int step = ZNS_APP_ICON_PIXELS + ICON_GAP;
  int rows = (count + ICONS_ACROSS - 1) / ICONS_ACROSS;
  for (int i = 0; i < count; i++) {
    int row = i / ICONS_ACROSS, column = i % ICONS_ACROSS;
    int in_row = row == rows - 1 ? count - row * ICONS_ACROSS : ICONS_ACROSS;
    zns_strip_draw_app(cr, apps[i],
        round((width - in_row * step + ICON_GAP) / 2.0) + column * step,
        round((height - rows * step + ICON_GAP) / 2.0) + row * step);
  }
  cairo_destroy(cr);
  cairo_surface_flush(surface);
  return surface;
}

/** Draws a frame's picture again if it would be another one. */
static void
zns_strip_update_picture(struct zn_shell *shell, int workspace)
{
  struct zns_strip *self = &shell->strip;
  bool light = zn_server_get_singleton()->light_theme;
  bool current = workspace == shell->desktop.current;
  const char *apps[ICONS_MAX];
  int count = zns_strip_collect(shell, workspace, apps);
  uint32_t drawn = 5381 + 2 * light + current;
  for (int i = 0; i < count; i++) {
    for (const char *c = apps[i]; *c; c++)
      drawn = drawn * 33 + (unsigned char)*c;
    drawn = drawn * 33 + ' ';
  }
  if (drawn == self->frames[workspace].drawn) return;
  self->frames[workspace].drawn = drawn;
  cairo_surface_t *picture =
      zns_strip_draw(workspace, current, apps, count, light);
  zna_frame_set_picture(self->frames[workspace].frame, picture);
  cairo_surface_destroy(picture);
}

/* --- the ray -------------------------------------------------------------- */

/** The frame it meets, how far away; -1 if none. */
static int
zns_strip_find(
    struct zns_strip *self, vec3 origin, vec3 direction, float *distance)
{
  float around = FRAME_GAP / 2.f;
  for (int i = 0; i < self->count; i++) {
    mat4 into;
    vec3 from, way;
    glm_mat4_inv(self->frames[i].transform, into);
    glm_mat4_mulv3(into, origin, 1, from);
    glm_mat4_mulv3(into, direction, 0, way);
    float t = -from[2] / way[2];
    float x = from[0] + t * way[0], y = -from[1] - t * way[1];
    if (!(t > 0) || !isfinite(t) || x < -around || y < -around ||
        x > self->size[0] + around || y > self->size[1] + around)
      continue;
    if (distance) *distance = t;
    return i;
  }
  return -1;
}

static void
zns_strip_light(struct zns_strip *self, int lit)
{
  if (self->lit == lit) return;
  if (self->lit >= 0) zna_frame_set_hovered(self->frames[self->lit].frame, false);
  if (lit >= 0) zna_frame_set_hovered(self->frames[lit].frame, true);
  self->lit = lit;
}

int
zns_strip_point(struct zn_shell *shell, vec3 origin, vec3 direction)
{
  struct zns_strip *self = &shell->strip;
  zns_strip_light(self, zns_strip_find(self, origin, direction, NULL));
  return self->lit;
}

static bool
zns_strip_ray_cast(void *user_data, vec3 origin, vec3 direction,
    mat4 transform, float *distance)
{
  UNUSED(transform);
  struct zn_shell *shell = user_data;
  float here;
  if (zns_strip_find(&shell->strip, origin, direction, &here) < 0 ||
      here >= *distance)
    return false;
  *distance = here;
  return true;
}

static bool
zns_strip_ray_motion(
    void *user_data, vec3 origin, vec3 direction, uint32_t time_msec)
{
  UNUSED(time_msec);
  zns_strip_point(user_data, origin, direction);
  return true;
}

static bool
zns_strip_ray_enter(void *user_data, vec3 origin, vec3 direction)
{
  zns_strip_point(user_data, origin, direction);
  return true;
}

static bool
zns_strip_ray_leave(void *user_data)
{
  struct zn_shell *shell = user_data;
  zns_strip_light(&shell->strip, -1);
  return true;
}

static bool
zns_strip_ray_button(void *user_data, uint32_t time_msec, uint32_t button,
    enum wlr_button_state state)
{
  UNUSED(time_msec);
  struct zn_shell *shell = user_data;
  struct zns_strip *self = &shell->strip;
  if (button != BTN_LEFT) return true;
  if (state == WLR_BUTTON_PRESSED) {
    self->pressed = self->lit;
  } else if (self->lit >= 0 && self->lit == self->pressed) {
    if (self->lit == shell->desktop.current)
      zns_overview_close(shell, NULL);
    else
      zns_desktop_switch_workspace(shell, self->lit, true);
  }
  return true;
}

static bool
zns_strip_ray_axis(void *user_data, uint32_t time_msec,
    enum wlr_axis_source source, enum wlr_axis_orientation orientation,
    double delta, int32_t delta_discrete)
{
  UNUSED(user_data);
  UNUSED(time_msec);
  UNUSED(source);
  UNUSED(orientation);
  UNUSED(delta);
  UNUSED(delta_discrete);
  return true;
}

static bool
zns_strip_ray_frame(void *user_data)
{
  UNUSED(user_data);
  return true;
}

static const struct zns_node_interface node_implementation = {
    .ray_cast = zns_strip_ray_cast,
    .ray_motion = zns_strip_ray_motion,
    .ray_enter = zns_strip_ray_enter,
    .ray_leave = zns_strip_ray_leave,
    .ray_button = zns_strip_ray_button,
    .ray_axis = zns_strip_ray_axis,
    .ray_frame = zns_strip_ray_frame,
};

/* --- showing it ----------------------------------------------------------- */

/** Only the first `count` frames are left. */
static void
zns_strip_shorten(struct zns_strip *self, int count)
{
  if (self->lit >= count) self->lit = -1;
  for (int i = count; i < self->count; i++) {
    zna_frame_destroy(self->frames[i].frame);
    memset(&self->frames[i], 0, sizeof self->frames[i]);
  }
  if (self->count > count) self->count = count;
}

void
zns_strip_show(struct zn_shell *shell, const struct zns_overview_field *field,
    float bottom)
{
  struct zns_strip *self = &shell->strip;
  struct zn_server *server = zn_server_get_singleton();
  int count = zns_desktop_workspace_count(shell);
  float room = (field->width + FRAME_GAP) / count - FRAME_GAP;
  self->size[0] = fminf(FRAME_WIDTH, room);
  self->size[1] = ZNS_STRIP_HEIGHT * self->size[0] / FRAME_WIDTH;
  if (self->node == NULL) {
    self->node = zns_node_create(
        shell->root, shell, &node_implementation, ZNS_NODE_STRIP);
    self->lit = -1;
  }

  zns_strip_shorten(self, count);
  for (int i = 0; i < count; i++) {
    float angle = (i - (count - 1) / 2.f) * (self->size[0] + FRAME_GAP) /
                  field->distance;
    vec3 way = {field->forward[0] * cosf(angle) - field->forward[2] * sinf(angle),
        0, field->forward[2] * cosf(angle) + field->forward[0] * sinf(angle)};
    float *center = self->frames[i].center;
    center[0] = field->head[0] + way[0] * field->distance;
    center[1] = bottom + self->size[1] / 2.f;
    center[2] = field->head[2] + way[2] * field->distance;
    vec4 *transform = self->frames[i].transform;
    glm_translate_make(transform, center);
    glm_rotate_y(transform, atan2f(-way[0], -way[2]), transform);
    glm_translate(
        transform, (vec3){-self->size[0] / 2.f, self->size[1] / 2.f, 0});

    if (i >= self->count) {
      self->frames[i].frame = zna_frame_create(server->appearance_system);
      if (self->frames[i].frame == NULL) return;
      self->count = i + 1;
    }
    zns_strip_update_picture(shell, i);
    zna_frame_show(self->frames[i].frame, transform, self->size, DENSITY,
        i == shell->desktop.current);
  }
}

void
zns_strip_hide(struct zn_shell *shell)
{
  zns_strip_shorten(&shell->strip, 0);
}

void
zns_strip_fini(struct zn_shell *shell)
{
  zns_strip_hide(shell);
  if (shell->strip.node) zns_node_destroy(shell->strip.node);
}
