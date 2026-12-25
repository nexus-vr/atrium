#include "zen/input/click-assist.h"

#include <cglm/vec3.h>
#include <linux/input-event-codes.h>
#include <wayland-server-core.h>

#include "zen-common.h"
#include "zen/appearance/ray.h"
#include "zen/ray.h"
#include "zen/server.h"

#define STEP_MSEC 33
#define RING_AFTER_MSEC 200  // no ring for every short rest

static struct zn_click_assist_settings settings;

static struct {
  zn_click_assist_send_t send;  // of what moved last
  vec3 point;                   // it holds still about there
  vec3 last;                    // and is there now
  struct wl_event_source *timer;
  uint32_t since_msec, total_msec;  // of the ring; total 0: none
  enum zn_click_assist_click next;

  bool pressed;     // a button, by hand
  bool waiting;     // ... of which no app has heard yet
  bool was_right;   // ... it became a right click
  bool dragging;    // pressed by holding still, until the next time
} self;

static void
zn_click_assist_show_ring(float ring)
{
  struct zn_ray *ray = zn_server_get_singleton()->scene->ray;
  if (ray->ring == ring) return;
  ray->ring = ring;
  zna_ray_commit(ray->appearance);
}

static void
zn_click_assist_stop_ring(void)
{
  self.total_msec = 0;
  if (self.timer) wl_event_source_timer_update(self.timer, 0);
  zn_click_assist_show_ring(0);
}

static void
zn_click_assist_click(uint32_t button)
{
  self.send(button, true);
  self.send(button, false);
}

/** Held still long enough. */
static void
zn_click_assist_act(void)
{
  if (self.waiting) {
    self.waiting = false;
    self.was_right = true;
    zn_click_assist_click(BTN_RIGHT);
    return;
  }

  enum zn_click_assist_click click = self.next;
  self.next = ZN_CLICK_ASSIST_SINGLE;
  if (self.dragging) {
    self.dragging = false;
    self.send(BTN_LEFT, false);
  } else if (click == ZN_CLICK_ASSIST_DRAG) {
    self.dragging = true;
    self.send(BTN_LEFT, true);
  } else {
    zn_click_assist_click(
        click == ZN_CLICK_ASSIST_RIGHT ? BTN_RIGHT : BTN_LEFT);
    if (click == ZN_CLICK_ASSIST_DOUBLE) zn_click_assist_click(BTN_LEFT);
  }
}

/** Resting on nothing is no click there. */
static bool
zn_click_assist_has_target(void)
{
  struct zn_server *server = zn_server_get_singleton();
  return self.waiting || self.dragging ||
         server->display_system == ZN_DISPLAY_SYSTEM_SCREEN ||
         server->scene->ray->length != DEFAULT_RAY_LENGTH;
}

static int
zn_click_assist_step(void *data)
{
  UNUSED(data);
  uint32_t passed = (uint32_t)zn_server_now_msec() - self.since_msec;
  if (self.total_msec == 0) return 0;
  if (!zn_click_assist_has_target()) {
    zn_click_assist_stop_ring();
  } else if (passed < self.total_msec) {
    if (passed >= RING_AFTER_MSEC)
      zn_click_assist_show_ring((float)passed / (float)self.total_msec);
    wl_event_source_timer_update(self.timer, STEP_MSEC);
  } else {
    zn_click_assist_stop_ring();
    zn_server_note_activity();
    zn_click_assist_act();
  }
  return 0;
}

static void
zn_click_assist_start_ring(uint32_t total_msec)
{
  zn_click_assist_stop_ring();
  if (total_msec == 0) return;
  self.since_msec = (uint32_t)zn_server_now_msec();
  self.total_msec = total_msec;
  if (self.timer == NULL)
    self.timer = wl_event_loop_add_timer(
        wl_display_get_event_loop(zn_server_get_singleton()->display),
        zn_click_assist_step, NULL);
  wl_event_source_timer_update(self.timer, STEP_MSEC);
}

bool
zn_click_assist_note_motion(vec3 point, zn_click_assist_send_t send)
{
  if (settings.still_msec == 0 && settings.held_msec == 0) return false;
  glm_vec3_copy(point, self.last);
  if (send == self.send &&
      glm_vec3_distance(point, self.point) <= settings.still_distance)
    return self.waiting;
  glm_vec3_copy(point, self.point);
  self.send = send;
  if (self.waiting) {  // moved while the button is down: it is a drag
    self.waiting = false;
    zn_click_assist_stop_ring();
    send(BTN_LEFT, true);
  } else if (!self.pressed) {
    zn_click_assist_start_ring(settings.still_msec);
  }
  return false;
}

bool
zn_click_assist_note_button(uint32_t button, bool pressed, bool may_wait,
    zn_click_assist_send_t send)
{
  self.pressed = pressed;
  if (pressed) {
    zn_click_assist_stop_ring();
    glm_vec3_copy(self.last, self.point);
    self.waiting = button == BTN_LEFT && may_wait && settings.held_msec > 0;
    self.was_right = false;
    if (self.dragging) {
      self.dragging = false;
      self.send(BTN_LEFT, false);
    }
    self.send = send;
    if (self.waiting) zn_click_assist_start_ring(settings.held_msec);
    return self.waiting;
  }

  if (self.waiting) {  // short enough: a click
    self.waiting = false;
    zn_click_assist_stop_ring();
    zn_click_assist_click(BTN_LEFT);
    return true;
  }
  bool was_right = self.was_right;
  self.was_right = false;
  return was_right;
}

void
zn_click_assist_stop(void)
{
  zn_click_assist_stop_ring();
  if (self.dragging) self.send(BTN_LEFT, false);
  self.dragging = self.waiting = self.was_right = self.pressed = false;
  self.send = NULL;
}

void
zn_click_assist_set(const struct zn_click_assist_settings *new_settings)
{
  zn_click_assist_stop();
  settings = *new_settings;
}

void
zn_click_assist_set_next(enum zn_click_assist_click click)
{
  self.next = click;
}
