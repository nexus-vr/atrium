#include "zen/input/shortcuts-inhibit.h"

#include <linux/input-event-codes.h>
#include <stdio.h>
#include <wlr/types/wlr_keyboard_shortcuts_inhibit_v1.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/xwayland.h>
#include <xwayland-keyboard-grab-unstable-v1-protocol.h>

#include "zen-common.h"
#include "zen/hook.h"
#include "zen/input/binding.h"
#include "zen/input/input-manager.h"
#include "zen/input/seat.h"
#include "zen/input/text-input.h"
#include "zen/server.h"
#include "zen/view.h"

/** What an app asked for. */
struct zn_inhibitor {
  struct wlr_surface *surface;  // it is about the window of this one
  struct wlr_keyboard_shortcuts_inhibitor_v1 *wayland;  // or ...
  struct wl_resource *x11;                              // a grab in X11
  bool asked, allowed;
  struct wl_list link;
  struct wl_listener destroy_listener;  // of what it is, and of the surface
  struct wl_listener surface_destroy_listener;
};

static struct wl_list inhibitors;
static struct wl_event_source *question;  // is about to be asked
static struct zn_binding *restore;  // Super+Escape
static struct wl_listener new_inhibitor_listener, focus_change_listener;

static struct zn_view *
zn_inhibitor_get_view(struct zn_inhibitor *self)
{
  struct zn_view *view;
  struct wlr_surface *root = wlr_surface_get_root_surface(self->surface);
  wl_list_for_each (view, &zn_server_get_singleton()->scene->view_list, link) {
    if (view->surface == root) return view;
  }
  return NULL;
}

static bool
zn_inhibitor_has_keyboard(struct zn_inhibitor *self)
{
  struct wlr_surface *focused = zn_server_get_singleton()
                                    ->input_manager->seat->wlr_seat
                                    ->keyboard_state.focused_surface;
  return focused && wlr_surface_get_root_surface(focused) ==
                        wlr_surface_get_root_surface(self->surface);
}

static void
zn_inhibitor_set_allowed(struct zn_inhibitor *self, bool allowed)
{
  if (self->allowed == allowed) return;
  self->allowed = allowed;
  if (self->wayland == NULL) return;
  if (allowed) {
    wlr_keyboard_shortcuts_inhibitor_v1_activate(self->wayland);
  } else {
    wlr_keyboard_shortcuts_inhibitor_v1_deactivate(self->wayland);
  }
}

/** Asks about the window with the keyboard, once for each request. */
static void
zn_shortcuts_inhibit_ask(void *data)
{
  UNUSED(data);
  question = NULL;
  struct zn_inhibitor *self;
  wl_list_for_each (self, &inhibitors, link) {
    if (self->asked || !zn_inhibitor_has_keyboard(self)) continue;
    unsigned long id = zn_text_input_window_id(zn_inhibitor_get_view(self));
    if (id == 0) continue;
    char word[48];
    snprintf(word, sizeof word, "all-keys:%lu%s", id, self->x11 ? " x11" : "");
    self->asked = true;
    zn_hook_run("shortcut", word);
  }
}

/** In a moment: a new window has the keyboard before it has a number. */
static void
zn_shortcuts_inhibit_ask_soon(void)
{
  struct zn_server *server = zn_server_get_singleton();
  if (question == NULL)
    question = wl_event_loop_add_idle(wl_display_get_event_loop(server->display),
        zn_shortcuts_inhibit_ask, NULL);
}

static void
zn_inhibitor_destroy(struct zn_inhibitor *self)
{
  if (self->x11) wl_resource_set_user_data(self->x11, NULL);
  wl_list_remove(&self->destroy_listener.link);
  wl_list_remove(&self->surface_destroy_listener.link);
  wl_list_remove(&self->link);
  free(self);
}

static void
zn_inhibitor_handle_destroy(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_inhibitor *self = zn_container_of(listener, self, destroy_listener);
  zn_inhibitor_destroy(self);
}

static void
zn_inhibitor_handle_surface_destroy(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_inhibitor *self =
      zn_container_of(listener, self, surface_destroy_listener);
  zn_inhibitor_destroy(self);
}

static struct zn_inhibitor *
zn_inhibitor_create(struct wlr_surface *surface)
{
  struct zn_inhibitor *self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    return NULL;
  }
  self->surface = surface;
  self->destroy_listener.notify = zn_inhibitor_handle_destroy;
  wl_list_init(&self->destroy_listener.link);
  self->surface_destroy_listener.notify = zn_inhibitor_handle_surface_destroy;
  wl_signal_add(&surface->events.destroy, &self->surface_destroy_listener);
  wl_list_insert(&inhibitors, &self->link);
  return self;
}

static void
zn_shortcuts_inhibit_handle_new(struct wl_listener *listener, void *data)
{
  UNUSED(listener);
  struct wlr_keyboard_shortcuts_inhibitor_v1 *inhibitor = data;
  struct zn_inhibitor *self = zn_inhibitor_create(inhibitor->surface);
  if (self == NULL) return;
  self->wayland = inhibitor;
  wl_signal_add(&inhibitor->events.destroy, &self->destroy_listener);
  zn_shortcuts_inhibit_ask_soon();
}

static void
zn_shortcuts_inhibit_handle_focus_change(
    struct wl_listener *listener, void *data)
{
  UNUSED(listener);
  UNUSED(data);
  if (!wl_list_empty(&inhibitors)) zn_shortcuts_inhibit_ask_soon();
}

/* --- zwp_xwayland_keyboard_grab_manager_v1, only for Xwayland --------------- */

static void
zn_x11_grab_destroy(struct wl_client *client, struct wl_resource *resource)
{
  UNUSED(client);
  wl_resource_destroy(resource);
}

static const struct zwp_xwayland_keyboard_grab_v1_interface grab_impl = {
    .destroy = zn_x11_grab_destroy,
};

static void
zn_x11_grab_handle_destroy(struct wl_resource *resource)
{
  struct zn_inhibitor *self = wl_resource_get_user_data(resource);
  if (self) zn_inhibitor_destroy(self);
}

static void
zn_x11_grab_keyboard(struct wl_client *client, struct wl_resource *manager,
    uint32_t id, struct wl_resource *surface, struct wl_resource *seat)
{
  UNUSED(seat);
  struct wl_resource *grab =
      wl_resource_create(client, &zwp_xwayland_keyboard_grab_v1_interface,
          wl_resource_get_version(manager), id);
  if (grab == NULL) {
    wl_client_post_no_memory(client);
    return;
  }
  struct wlr_xwayland *xwayland = zn_server_get_singleton()->xwayland;
  struct zn_inhibitor *self = NULL;
  if (xwayland && xwayland->server->client == client)
    self = zn_inhibitor_create(wlr_surface_from_resource(surface));
  if (self) self->x11 = grab;
  wl_resource_set_implementation(
      grab, &grab_impl, self, zn_x11_grab_handle_destroy);
  if (self) zn_shortcuts_inhibit_ask_soon();
}

static const struct zwp_xwayland_keyboard_grab_manager_v1_interface
    grab_manager_impl = {
        .destroy = zn_x11_grab_destroy,
        .grab_keyboard = zn_x11_grab_keyboard,
};

static void
zn_x11_grab_manager_bind(
    struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
  UNUSED(data);
  struct wl_resource *resource = wl_resource_create(client,
      &zwp_xwayland_keyboard_grab_manager_v1_interface, (int)version, id);
  if (resource == NULL) {
    wl_client_post_no_memory(client);
    return;
  }
  wl_resource_set_implementation(resource, &grab_manager_impl, NULL, NULL);
}

/* --------------------------------------------------------------------------- */

static void
zn_shortcuts_inhibit_handle_restore(uint32_t time_msec, uint32_t key, void *data)
{
  UNUSED(time_msec);
  UNUSED(key);
  UNUSED(data);
  struct zn_inhibitor *self;
  wl_list_for_each (self, &inhibitors, link) {
    if (zn_inhibitor_has_keyboard(self)) zn_inhibitor_set_allowed(self, false);
  }
}

bool
zn_shortcuts_inhibit_is_active(void)
{
  struct zn_inhibitor *self;
  wl_list_for_each (self, &inhibitors, link) {
    if (self->allowed && zn_inhibitor_has_keyboard(self)) return true;
  }
  return false;
}

bool
zn_shortcuts_inhibit_skips(struct zn_binding *binding, bool active)
{
  if (binding == restore) return !active;
  return active &&
         !(binding->modifiers == (WLR_MODIFIER_CTRL | WLR_MODIFIER_ALT) &&
             KEY_F1 <= binding->key && binding->key <= KEY_F10);
}

void
zn_shortcuts_inhibit_allow(unsigned long window_id, bool allow)
{
  struct zn_inhibitor *self;
  wl_list_for_each (self, &inhibitors, link) {
    if (self->asked &&
        zn_text_input_window_id(zn_inhibitor_get_view(self)) == window_id)
      zn_inhibitor_set_allowed(self, allow);
  }
}

void
zn_shortcuts_inhibit_init(struct wl_display *display)
{
  struct zn_input_manager *manager = zn_server_get_singleton()->input_manager;
  wl_list_init(&inhibitors);
  restore = zn_input_manager_add_keysym_binding(manager, XKB_KEY_Escape,
      WLR_MODIFIER_LOGO, zn_shortcuts_inhibit_handle_restore, NULL);

  struct wlr_keyboard_shortcuts_inhibit_manager_v1 *global =
      wlr_keyboard_shortcuts_inhibit_v1_create(display);
  if (global) {
    new_inhibitor_listener.notify = zn_shortcuts_inhibit_handle_new;
    wl_signal_add(&global->events.new_inhibitor, &new_inhibitor_listener);
  }
  wl_global_create(display, &zwp_xwayland_keyboard_grab_manager_v1_interface, 1,
      NULL, zn_x11_grab_manager_bind);

  focus_change_listener.notify = zn_shortcuts_inhibit_handle_focus_change;
  wl_signal_add(&manager->seat->wlr_seat->keyboard_state.events.focus_change,
      &focus_change_listener);
}
