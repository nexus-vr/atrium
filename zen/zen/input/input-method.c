#include "zen/input/input-method.h"

#include <string.h>
#include <wlr/types/wlr_input_method_v2.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_text_input_v3.h>
#include <wlr/types/wlr_virtual_keyboard_v1.h>

#include "zen-common.h"
#include "zen/input/input-manager.h"
#include "zen/input/text-input.h"
#include "zen/scene.h"
#include "zen/server.h"
#include "zen/view-child.h"
#include "zen/view.h"

/* --- its suggestions: a child of the window with the text box ------------- */

struct zn_input_popup {
  struct zn_input_method *method;
  struct wlr_input_popup_surface_v2 *wlr_popup;
  struct zn_view_child *child;     // nullable: it isn't shown
  struct wl_list link;
  struct wl_listener map_listener;
  struct wl_listener unmap_listener;
  struct wl_listener destroy_listener;
};

static struct wl_list popups = {&popups, &popups};

// the window with popups can also be asked about them
static struct zn_view *popup_view;  // nullable
static const struct zn_view_interface *usual_impl;
static struct zn_view_interface popup_impl;

static void
zn_input_popup_get_toplevel_coords(struct zn_view_child *child, double child_sx,
    double child_sy, double *toplevel_sx, double *toplevel_sy)
{
  struct zn_input_popup *self = child->user_data;
  struct wlr_text_input_v3 *text_input = self->method->text_input;
  struct wlr_box line = {0};  // the one with the text cursor
  if (text_input) line = text_input->current.cursor_rectangle;
  int room = child->view ? child->view->surface->current.width -
                               child->surface->current.width
                         : 0;
  int x = line.x < room ? line.x : room;
  *toplevel_sx = (x > 0 ? x : 0) + child_sx;
  *toplevel_sy = line.y + line.height + child_sy;
}

static const struct zn_view_child_interface zn_input_popup_impl = {
    .get_toplevel_coords = zn_input_popup_get_toplevel_coords,
};

static struct wlr_surface *
zn_input_popup_view_get_surface_at(struct zn_view *view, double view_sx,
    double view_sy, double *surface_x, double *surface_y)
{
  struct zn_input_popup *self;
  wl_list_for_each (self, &popups, link) {
    if (self->child == NULL) continue;
    double x, y;
    zn_input_popup_get_toplevel_coords(self->child, 0, 0, &x, &y);
    struct wlr_surface *hit = wlr_surface_surface_at(self->child->surface,
        view_sx - x, view_sy - y, surface_x, surface_y);
    if (hit) return hit;
  }
  return usual_impl->get_wlr_surface_at(
      view, view_sx, view_sy, surface_x, surface_y);
}

static void
zn_input_popup_view_for_each_popup_surface(
    struct zn_view *view, wlr_surface_iterator_func_t iterator, void *user_data)
{
  usual_impl->for_each_popup_surface(view, iterator, user_data);
  struct zn_input_popup *self;
  wl_list_for_each (self, &popups, link) {
    if (self->child == NULL) continue;
    double x, y;
    zn_input_popup_get_toplevel_coords(self->child, 0, 0, &x, &y);
    iterator(self->child->surface, (int)x, (int)y, user_data);
  }
}

static void
zn_input_popup_hide(struct zn_input_popup *self)
{
  if (self->child == NULL) return;
  struct zn_view *view = self->child->view;  // NULL if it has closed
  zn_view_child_destroy(self->child);
  self->child = NULL;

  wl_list_for_each (self, &popups, link) {
    if (self->child) return;
  }
  if (view) view->impl = usual_impl;
  popup_view = NULL;
}

static void
zn_input_popup_handle_map(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_input_popup *self = zn_container_of(listener, self, map_listener);
  struct zn_server *server = zn_server_get_singleton();
  struct zn_view *view = server->scene->focused_view;
  if (view == NULL || self->child) return;

  if (popup_view != view) {  // others belong to a window without the keyboard
    struct zn_input_popup *other;
    wl_list_for_each (other, &popups, link) zn_input_popup_hide(other);
    popup_view = view;
    usual_impl = view->impl;
    popup_impl = *usual_impl;
    popup_impl.get_wlr_surface_at = zn_input_popup_view_get_surface_at;
    popup_impl.for_each_popup_surface =
        zn_input_popup_view_for_each_popup_surface;
    view->impl = &popup_impl;
  }
  self->child = zn_view_child_create(
      self->wlr_popup->surface, view, &zn_input_popup_impl, self);
}

static void
zn_input_popup_handle_unmap(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_input_popup *self = zn_container_of(listener, self, unmap_listener);
  zn_input_popup_hide(self);
}

static void
zn_input_popup_handle_destroy(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_input_popup *self =
      zn_container_of(listener, self, destroy_listener);
  zn_input_popup_hide(self);
  wl_list_remove(&self->link);
  wl_list_remove(&self->map_listener.link);
  wl_list_remove(&self->unmap_listener.link);
  wl_list_remove(&self->destroy_listener.link);
  free(self);
}

static void
zn_input_method_handle_new_popup(struct wl_listener *listener, void *data)
{
  struct wlr_input_popup_surface_v2 *wlr_popup = data;
  struct zn_input_popup *self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    return;
  }
  self->method = zn_container_of(listener, self->method, new_popup_listener);
  self->wlr_popup = wlr_popup;
  wl_list_insert(&popups, &self->link);
  self->map_listener.notify = zn_input_popup_handle_map;
  wl_signal_add(&wlr_popup->events.map, &self->map_listener);
  self->unmap_listener.notify = zn_input_popup_handle_unmap;
  wl_signal_add(&wlr_popup->events.unmap, &self->unmap_listener);
  self->destroy_listener.notify = zn_input_popup_handle_destroy;
  wl_signal_add(&wlr_popup->events.destroy, &self->destroy_listener);
}

/* --- text ------------------------------------------------------------------ */

void
zn_input_method_update(
    struct zn_input_method *self, struct wlr_text_input_v3 *text_input)
{
  struct wlr_input_method_v2 *program = self->program;
  struct wlr_text_input_v3 *before = self->text_input;
  if (!self->wanted) text_input = NULL;
  self->text_input = text_input;
  if (program == NULL || (text_input == NULL && before == NULL)) return;

  if (before && before != text_input)
    wlr_input_method_v2_send_deactivate(program);
  if (text_input && before != text_input)
    wlr_input_method_v2_send_activate(program);
  if (text_input) {
    struct wlr_text_input_v3_state *state = &text_input->current;
    if (text_input->active_features &
        WLR_TEXT_INPUT_V3_FEATURE_SURROUNDING_TEXT)
      wlr_input_method_v2_send_surrounding_text(program,
          state->surrounding.text, state->surrounding.cursor,
          state->surrounding.anchor);
    wlr_input_method_v2_send_text_change_cause(
        program, state->text_change_cause);
    if (text_input->active_features & WLR_TEXT_INPUT_V3_FEATURE_CONTENT_TYPE)
      wlr_input_method_v2_send_content_type(program, state->content_type.hint,
          state->content_type.purpose);

    struct zn_input_popup *popup;
    wl_list_for_each (popup, &popups, link) {
      struct wlr_box *line = &state->cursor_rectangle;
      wlr_input_popup_surface_v2_send_text_input_rectangle(popup->wlr_popup,
          &(struct wlr_box){0, -line->height, line->width, line->height});
      // it moves along, as if it had changed itself
      if (popup->child)
        popup->child->commit_listener.notify(
            &popup->child->commit_listener, NULL);
    }
  }
  wlr_input_method_v2_send_done(program);
}

static void
zn_input_method_handle_commit(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_input_method *self =
      zn_container_of(listener, self, commit_listener);
  struct wlr_input_method_v2_state *state = &self->program->current;
  if (self->text_input == NULL) return;
  if (state->preedit.text)
    wlr_text_input_v3_send_preedit_string(self->text_input, state->preedit.text,
        state->preedit.cursor_begin, state->preedit.cursor_end);
  if (state->delete.before_length || state->delete.after_length)
    wlr_text_input_v3_send_delete_surrounding_text(self->text_input,
        state->delete.before_length, state->delete.after_length);
  if (state->commit_text)
    wlr_text_input_v3_send_commit_string(self->text_input, state->commit_text);
  wlr_text_input_v3_send_done(self->text_input);
}

/* --- keys -------------------------------------------------------------------- */

bool
zn_input_method_is_its_own(
    struct zn_input_method *self, struct wlr_input_device *device)
{
  struct wlr_virtual_keyboard_v1 *virtual =
      wlr_input_device_get_virtual_keyboard(device);
  return virtual && self->program &&
         wl_resource_get_client(virtual->resource) ==
             wl_resource_get_client(self->program->resource);
}

/** Nullable: it doesn't want this keyboard's keys now. */
static struct wlr_input_method_keyboard_grab_v2 *
zn_input_method_get_grab(
    struct zn_input_method *self, struct wlr_input_device *device)
{
  if (self->program == NULL || self->program->keyboard_grab == NULL ||
      zn_input_method_is_its_own(self, device))
    return NULL;
  if (wlr_input_device_get_virtual_keyboard(device)) {
    const char *name = xkb_keymap_layout_get_name(device->keyboard->keymap, 0);
    if (name && strcmp(name, "ready text") == 0) return NULL;  // zen-type.c
  }
  return self->program->keyboard_grab;
}

bool
zn_input_method_take_key(struct zn_input_method *self,
    struct wlr_input_device *device, struct wlr_event_keyboard_key *event)
{
  struct wlr_input_method_keyboard_grab_v2 *grab =
      zn_input_method_get_grab(self, device);
  bool pressed = event->state == WL_KEYBOARD_KEY_STATE_PRESSED;
  if (grab == NULL || event->keycode >= KEY_CNT ||
      (pressed ? self->text_input == NULL : !self->keys[event->keycode]))
    return false;
  self->keys[event->keycode] = pressed;
  wlr_input_method_keyboard_grab_v2_set_keyboard(grab, device->keyboard);
  wlr_input_method_keyboard_grab_v2_send_key(
      grab, event->time_msec, event->keycode, event->state);
  return true;
}

bool
zn_input_method_take_modifiers(
    struct zn_input_method *self, struct wlr_input_device *device)
{
  struct wlr_input_method_keyboard_grab_v2 *grab =
      zn_input_method_get_grab(self, device);
  if (grab == NULL || self->text_input == NULL) return false;
  wlr_input_method_keyboard_grab_v2_set_keyboard(grab, device->keyboard);
  wlr_input_method_keyboard_grab_v2_send_modifiers(
      grab, &device->keyboard->modifiers);
  return true;
}

static void
zn_input_method_handle_grab(struct wl_listener *listener, void *data)
{
  struct zn_input_method *self = zn_container_of(listener, self, grab_listener);
  struct wlr_input_method_keyboard_grab_v2 *grab = data;
  memset(self->keys, 0, sizeof self->keys);
  // it wants to know the layout before the first key
  wlr_input_method_keyboard_grab_v2_set_keyboard(
      grab, wlr_seat_get_keyboard(self->program->seat));
}

/* --------------------------------------------------------------------------- */

static void
zn_input_method_handle_destroy(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_input_method *self =
      zn_container_of(listener, self, destroy_listener);
  self->program = NULL;
  wl_list_remove(&self->commit_listener.link);
  wl_list_remove(&self->grab_listener.link);
  wl_list_remove(&self->new_popup_listener.link);
  wl_list_remove(&self->destroy_listener.link);
}

static void
zn_input_method_handle_new_program(struct wl_listener *listener, void *data)
{
  struct zn_input_method *self =
      zn_container_of(listener, self, new_program_listener);
  struct wlr_input_method_v2 *program = data;
  if (self->program) {
    wlr_input_method_v2_send_unavailable(program);
    return;
  }
  self->program = program;
  wl_signal_add(&program->events.commit, &self->commit_listener);
  wl_signal_add(&program->events.grab_keyboard, &self->grab_listener);
  wl_signal_add(&program->events.new_popup_surface, &self->new_popup_listener);
  wl_signal_add(&program->events.destroy, &self->destroy_listener);

  // a text box may have the keyboard already
  self->text_input = NULL;
  zn_text_input_relay_tell_input_method(
      zn_server_get_singleton()->input_manager->text_input_relay);
}

void
zn_input_method_init(struct zn_input_method *self, struct wl_display *display)
{
  struct wlr_input_method_manager_v2 *manager =
      wlr_input_method_manager_v2_create(display);
  self->commit_listener.notify = zn_input_method_handle_commit;
  self->grab_listener.notify = zn_input_method_handle_grab;
  self->new_popup_listener.notify = zn_input_method_handle_new_popup;
  self->destroy_listener.notify = zn_input_method_handle_destroy;
  self->new_program_listener.notify = zn_input_method_handle_new_program;
  if (manager)
    wl_signal_add(&manager->events.input_method, &self->new_program_listener);
}
