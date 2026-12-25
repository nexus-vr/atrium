#include "zen/input/text-input.h"

#include <stdio.h>
#include <string.h>
#include <text-input-unstable-v3-protocol.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_text_input_v3.h>
#include <zen-common.h>

#include "zen/board.h"
#include "zen/cursor.h"
#include "zen/scene.h"
#include "zen/server.h"
#include "zen/view.h"

#define KEYS_MSEC 10000   // a real keyboard counts as in use this long
#define CLICK_MSEC 1500   // a text box that opens this soon after a click...
#define AGAIN_MSEC 500    // ... or one that had the keyboard already
#define QUIET_MSEC 300    // that one's app may as well say nothing
#define LINE_MARGIN 12    // pixels around the line with the text cursor

struct zn_text_input {
  struct zn_text_input_relay *relay;
  struct wlr_text_input_v3 *wlr_text_input;
  struct wl_list link;  // zn_text_input_relay::text_inputs

  struct wl_listener enable_listener;
  struct wl_listener commit_listener;
  struct wl_listener disable_listener;
  struct wl_listener destroy_listener;
};

static const char *
zn_text_input_get_kind(struct wlr_text_input_v3 *text_input)
{
  switch (text_input->current.content_type.purpose) {
    case ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_PIN:
      return "pin";
    case ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_PASSWORD:
      return "password";
    case ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_DIGITS:
      return "digits";
    case ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_NUMBER:
      return "number";
    case ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_PHONE:
      return "phone";
    case ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_URL:
      return "url";
    case ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_EMAIL:
      return "email";
    case ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_TERMINAL:
      return "terminal";
    default:
      return text_input->current.content_type.hint &
                     (ZWP_TEXT_INPUT_V3_CONTENT_HINT_HIDDEN_TEXT |
                         ZWP_TEXT_INPUT_V3_CONTENT_HINT_SENSITIVE_DATA)
                 ? "password"
                 : "text";
  }
}

/** The one of the text box that has the keyboard; NULL if none says so. */
static struct wlr_text_input_v3 *
zn_text_input_relay_get_active(struct zn_text_input_relay *self)
{
  struct zn_text_input *text_input;
  wl_list_for_each (text_input, &self->text_inputs, link) {
    if (text_input->wlr_text_input->focused_surface &&
        text_input->wlr_text_input->current_enabled)
      return text_input->wlr_text_input;
  }
  return NULL;
}

static void
zn_text_input_relay_publish(void *data)
{
  struct zn_text_input_relay *self = data;
  struct zn_server *server = zn_server_get_singleton();
  struct wlr_text_input_v3 *active = zn_text_input_relay_get_active(self);
  self->publish_source = NULL;

  char json[256], path[512], tmp[520];
  snprintf(json, sizeof json,
      "{\"active\":%s,\"window\":%lu,\"kind\":\"%s\",\"asked\":%u,"
      "\"click\":%u,\"clicked\":%lu,\"at\":[%d,%d],\"keys\":%s}\n",
      active ? "true" : "false",
      zn_text_input_window_id(server->scene->focused_view),
      active ? zn_text_input_get_kind(active) : "text", self->asked,
      self->click, self->clicked, self->click_x, self->click_y,
      self->keys ? "true" : "false");
  if (self->last && strcmp(self->last, json) == 0) return;
  free(self->last);
  self->last = strdup(json);

  const char *runtime = getenv("XDG_RUNTIME_DIR");
  snprintf(path, sizeof path, "%s/zen-text-input.json", runtime ? runtime : "");
  snprintf(tmp, sizeof tmp, "%s.tmp", path);
  FILE *file = fopen(tmp, "w");
  if (file == NULL) return;
  fputs(json, file);
  fclose(file);
  rename(tmp, path);
}

/** Once all that belongs together has happened. */
static void
zn_text_input_relay_schedule(struct zn_text_input_relay *self)
{
  if (self->publish_source) return;
  self->publish_source = wl_event_loop_add_idle(
      zn_server_get_singleton()->loop, zn_text_input_relay_publish, self);
}

void
zn_text_input_relay_tell_input_method(struct zn_text_input_relay *self)
{
  struct wlr_text_input_v3 *active = zn_text_input_relay_get_active(self);
  const char *kind = active ? zn_text_input_get_kind(active) : "";
  if (strcmp(kind, "password") == 0 || strcmp(kind, "pin") == 0) active = NULL;
  zn_input_method_update(&self->input_method, active);
}

/** The text box turned on, or its text cursor moved: because of a click? */
static void
zn_text_input_relay_answer(struct zn_text_input_relay *self, int64_t within)
{
  if (!self->click_answered &&
      zn_server_now_msec() - self->click_msec < within) {
    self->click_answered = true;
    self->asked++;
  }
  zn_text_input_relay_schedule(self);
}

/** The app said nothing. A click in a text box that had the keyboard already
 * may change nothing for it; one elsewhere would mostly have turned that off
 * by now, or was not on the line of the text cursor, if we were told that. */
static int
zn_text_input_relay_handle_quiet(void *data)
{
  struct zn_text_input_relay *self = data;
  struct zn_view *view = zn_server_get_singleton()->scene->focused_view;
  struct wlr_text_input_v3 *active = zn_text_input_relay_get_active(self);
  if (active == NULL || zn_text_input_window_id(view) != self->clicked)
    return 0;
  struct wlr_box *line = &active->current.cursor_rectangle;
  if (line->height == 0 ||
      (self->click_y > line->y - LINE_MARGIN &&
          self->click_y < line->y + line->height + LINE_MARGIN))
    zn_text_input_relay_answer(self, CLICK_MSEC);
  return 0;
}

static void
zn_text_input_handle_enable(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_text_input *self =
      zn_container_of(listener, self, enable_listener);
  zn_text_input_relay_tell_input_method(self->relay);
  zn_text_input_relay_answer(self->relay, CLICK_MSEC);
}

static void
zn_text_input_handle_commit(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_text_input *self =
      zn_container_of(listener, self, commit_listener);
  if (!self->wlr_text_input->current_enabled) return;
  zn_text_input_relay_tell_input_method(self->relay);
  zn_text_input_relay_answer(self->relay, AGAIN_MSEC);
}

static void
zn_text_input_handle_disable(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_text_input *self =
      zn_container_of(listener, self, disable_listener);
  if (zn_text_input_relay_get_active(self->relay) == NULL)
    zn_compose_reset(&self->relay->compose);
  zn_text_input_relay_tell_input_method(self->relay);
  zn_text_input_relay_schedule(self->relay);
}

static void
zn_text_input_destroy(struct zn_text_input *self)
{
  zn_text_input_relay_schedule(self->relay);
  wl_list_remove(&self->link);
  zn_text_input_relay_tell_input_method(self->relay);
  wl_list_remove(&self->enable_listener.link);
  wl_list_remove(&self->commit_listener.link);
  wl_list_remove(&self->disable_listener.link);
  wl_list_remove(&self->destroy_listener.link);
  free(self);
}

static void
zn_text_input_handle_destroy(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_text_input *self =
      zn_container_of(listener, self, destroy_listener);
  zn_text_input_destroy(self);
}

/** Text inputs of the app that has the keyboard know it. */
static void
zn_text_input_set_focus(
    struct zn_text_input *self, struct wlr_surface *surface)
{
  struct wlr_text_input_v3 *text_input = self->wlr_text_input;
  if (surface && wl_resource_get_client(surface->resource) !=
                     wl_resource_get_client(text_input->resource))
    surface = NULL;
  if (text_input->focused_surface == surface) return;
  if (text_input->focused_surface) wlr_text_input_v3_send_leave(text_input);
  if (surface) wlr_text_input_v3_send_enter(text_input, surface);
}

static void
zn_text_input_relay_handle_focus_change(
    struct wl_listener *listener, void *data)
{
  struct zn_text_input_relay *self =
      zn_container_of(listener, self, focus_change_listener);
  struct wlr_seat_keyboard_focus_change_event *event = data;
  struct zn_text_input *text_input;
  wl_list_for_each (text_input, &self->text_inputs, link) {
    zn_text_input_set_focus(text_input, event->new_surface);
  }
  zn_compose_reset(&self->compose);
  zn_text_input_relay_tell_input_method(self);
  zn_text_input_relay_schedule(self);
}

static void
zn_text_input_relay_handle_new_text_input(
    struct wl_listener *listener, void *data)
{
  struct zn_text_input_relay *self =
      zn_container_of(listener, self, new_text_input_listener);
  struct wlr_text_input_v3 *wlr_text_input = data;
  struct zn_text_input *text_input = zalloc(sizeof *text_input);
  if (text_input == NULL) {
    zn_error("Failed to allocate memory");
    return;
  }

  text_input->relay = self;
  text_input->wlr_text_input = wlr_text_input;
  wl_list_insert(&self->text_inputs, &text_input->link);

  text_input->enable_listener.notify = zn_text_input_handle_enable;
  wl_signal_add(&wlr_text_input->events.enable, &text_input->enable_listener);
  text_input->commit_listener.notify = zn_text_input_handle_commit;
  wl_signal_add(&wlr_text_input->events.commit, &text_input->commit_listener);
  text_input->disable_listener.notify = zn_text_input_handle_disable;
  wl_signal_add(&wlr_text_input->events.disable, &text_input->disable_listener);
  text_input->destroy_listener.notify = zn_text_input_handle_destroy;
  wl_signal_add(&wlr_text_input->events.destroy, &text_input->destroy_listener);

  // its window may have the keyboard already
  zn_text_input_set_focus(
      text_input, zn_server_get_singleton()
                      ->input_manager->seat->wlr_seat->keyboard_state
                      .focused_surface);
}

void
zn_text_input_relay_note_click(struct zn_text_input_relay *self)
{
  int64_t now = zn_server_now_msec();
  if (self->keys && now - self->key_msec < KEYS_MSEC) return;
  self->keys = false;

  struct zn_cursor *cursor = zn_server_get_singleton()->scene->cursor;
  struct zn_view *view = NULL;
  if (cursor->board)
    zn_board_get_surface_at(
        cursor->board, cursor->x, cursor->y, NULL, NULL, &view);
  self->click++;
  self->clicked = zn_text_input_window_id(view);
  self->click_x = self->click_y = 0;
  if (view) {
    struct wlr_fbox box;
    zn_view_get_surface_fbox(view, &box);
    self->click_x = cursor->x - box.x;
    self->click_y = cursor->y - box.y;
  }
  self->click_msec = now;
  self->click_answered = false;
  wl_event_source_timer_update(self->quiet_source, QUIET_MSEC);
  zn_text_input_relay_schedule(self);
}

void
zn_text_input_relay_note_key(struct zn_text_input_relay *self)
{
  self->key_msec = zn_server_now_msec();
  if (self->keys) return;
  self->keys = true;
  zn_text_input_relay_schedule(self);
}

bool
zn_text_input_relay_take_key(struct zn_text_input_relay *self,
    struct xkb_state *xkb_state, uint32_t key, bool pressed)
{
  return zn_compose_notify_key(&self->compose,
      zn_text_input_relay_get_active(self), xkb_state, key, pressed);
}

struct zn_text_input_relay *
zn_text_input_relay_create(struct wl_display *display)
{
  struct zn_text_input_relay *self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    return NULL;
  }

  self->manager = wlr_text_input_manager_v3_create(display);
  if (self->manager == NULL) {
    zn_error("Failed to create a text input manager");
    free(self);
    return NULL;
  }
  wl_list_init(&self->text_inputs);
  zn_input_method_init(&self->input_method, display);
  self->click_answered = true;
  self->quiet_source =
      wl_event_loop_add_timer(zn_server_get_singleton()->loop,
          zn_text_input_relay_handle_quiet, self);

  self->new_text_input_listener.notify =
      zn_text_input_relay_handle_new_text_input;
  wl_signal_add(
      &self->manager->events.text_input, &self->new_text_input_listener);

  self->focus_change_listener.notify = zn_text_input_relay_handle_focus_change;
  wl_signal_add(&zn_server_get_singleton()
                     ->input_manager->seat->wlr_seat->keyboard_state.events
                     .focus_change,
      &self->focus_change_listener);

  zn_text_input_relay_schedule(self);
  return self;
}

void
zn_text_input_relay_destroy(struct zn_text_input_relay *self)
{
  struct zn_text_input *text_input, *tmp;
  wl_list_for_each_safe (text_input, tmp, &self->text_inputs, link) {
    zn_text_input_destroy(text_input);
  }
  if (self->publish_source) wl_event_source_remove(self->publish_source);
  wl_event_source_remove(self->quiet_source);
  wl_list_remove(&self->new_text_input_listener.link);
  wl_list_remove(&self->focus_change_listener.link);
  zn_compose_finish(&self->compose);
  free(self->last);
  free(self);
}
