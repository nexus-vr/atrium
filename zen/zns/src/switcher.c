#include "zns/switcher.h"

#include <linux/input-event-codes.h>
#include <wlr/types/wlr_keyboard.h>
#include <zen-common.h>

#include "zen/hook.h"
#include "zen/input/input-manager.h"
#include "zen/input/seat.h"
#include "zen/scene.h"
#include "zen/server.h"
#include "zns/shell.h"
#include "zns/view.h"
#include "zns/window-list.h"

#define HELD (WLR_MODIFIER_ALT | WLR_MODIFIER_LOGO)
#define SEARCH_TIMEOUT_MS 4000  // for a launcher that has yet to start

static struct wlr_seat *
zns_switcher_get_seat(void)
{
  return zn_server_get_singleton()->input_manager->seat->wlr_seat;
}

static uint32_t
zns_switcher_get_held(void)
{
  struct wlr_keyboard *keyboard =
      wlr_seat_get_keyboard(zns_switcher_get_seat());
  return keyboard ? wlr_keyboard_get_modifiers(keyboard) & HELD : 0;
}

static xkb_keysym_t
zns_switcher_get_keysym(uint32_t key)
{
  struct wlr_keyboard *keyboard =
      wlr_seat_get_keyboard(zns_switcher_get_seat());
  return keyboard && keyboard->xkb_state
             ? xkb_state_key_get_one_sym(keyboard->xkb_state, key + 8)
             : XKB_KEY_NoSymbol;
}

static bool
zns_switcher_is_open_while_held(struct zn_shell *shell)
{
  enum zns_overview_mode mode = shell->overview.mode;
  return mode == ZNS_OVERVIEW_WINDOWS || mode == ZNS_OVERVIEW_APPS ||
         mode == ZNS_OVERVIEW_GROUP;
}

/* --- keys ----------------------------------------------------------------- */

/** Closes the chosen window, or all of an app's. */
static void
zns_switcher_close_chosen(struct zn_shell *shell, bool app)
{
  struct zns_overview *overview = &shell->overview;
  struct zns_view *chosen = zns_overview_get_chosen(shell);
  for (int i = 0; chosen && i < overview->count; i++) {
    struct zns_view *view = overview->views[i];
    if (view == chosen ||
        (app && view->overview.cell == chosen->overview.cell))
      view->zn_view->impl->close(view->zn_view);
  }
}

/** Keys that mean something in the overview, whatever is held with them. */
static bool
zns_switcher_press(struct zn_shell *shell, xkb_keysym_t key)
{
  switch (key) {
    case XKB_KEY_Escape:
      zns_overview_close(shell, NULL);
      return true;
    case XKB_KEY_Return:
    case XKB_KEY_KP_Enter:
      zns_overview_close(shell, zns_overview_get_chosen(shell));
      return true;
    case XKB_KEY_Left:
    case XKB_KEY_Right:
      zns_overview_step(shell, key == XKB_KEY_Left ? -1 : 1, 0);
      return true;
    case XKB_KEY_Up:
    case XKB_KEY_Down:
      zns_overview_step(shell, 0, key == XKB_KEY_Up ? -1 : 1);
      return true;
    case XKB_KEY_Tab:
    case XKB_KEY_ISO_Left_Tab:
      if (shell->overview.mode != ZNS_OVERVIEW_BROWSE) return false;
      zns_overview_step(shell, key == XKB_KEY_Tab ? 1 : -1, 0);
      return true;
    case XKB_KEY_Page_Up:
    case XKB_KEY_Page_Down:
      if (shell->overview.mode != ZNS_OVERVIEW_BROWSE) return false;
      zns_desktop_switch_workspace(shell,
          shell->desktop.current + (key == XKB_KEY_Page_Up ? -1 : 1), true);
      return true;
    case XKB_KEY_w:
    case XKB_KEY_W:
    case XKB_KEY_F4:
      if (!zns_switcher_is_open_while_held(shell)) return false;
      zns_switcher_close_chosen(shell, false);
      return true;
    case XKB_KEY_q:
    case XKB_KEY_Q:
      if (shell->overview.mode != ZNS_OVERVIEW_APPS) return false;
      zns_switcher_close_chosen(shell, true);
      return true;
    default:
      return false;
  }
}

bool
zns_switcher_take_shortcut(struct zn_shell *shell, uint32_t key)
{
  struct wlr_keyboard *keyboard =
      wlr_seat_get_keyboard(zns_switcher_get_seat());
  if (!zns_overview_is_open(shell) || keyboard == NULL ||
      shell->overview.mode == ZNS_OVERVIEW_BESIDE)
    return false;
  // Ctrl+Alt or Super+Alt and an arrow still go to another workspace
  uint32_t held = wlr_keyboard_get_modifiers(keyboard);
  if ((held & WLR_MODIFIER_CTRL) || (held & HELD) == HELD) return false;
  return zns_switcher_press(shell, zns_switcher_get_keysym(key));
}

static bool
zns_switcher_is_modifier(xkb_keysym_t key)
{
  return (key >= XKB_KEY_Shift_L && key <= XKB_KEY_Hyper_R) ||
         (key >= XKB_KEY_ISO_Lock && key <= XKB_KEY_ISO_Level5_Lock) ||
         key == XKB_KEY_Mode_switch || key == XKB_KEY_Num_Lock;
}

/** For the launcher, once it is there. */
static void
zns_switcher_type(struct zns_switcher *self, xkb_keysym_t key)
{
  if (key == XKB_KEY_NoSymbol || zns_switcher_is_modifier(key) ||
      self->typed_count == ZNS_SWITCHER_TYPED_MAX)
    return;
  self->typed[self->typed_count++] = key;
}

static void
zns_switcher_handle_key(struct wlr_seat_keyboard_grab *grab,
    uint32_t time_msec, uint32_t key, uint32_t state)
{
  struct zn_server *server = zn_server_get_singleton();
  struct zn_shell *shell = server->shell;
  struct zns_switcher *self = &shell->switcher;
  struct zn_view *focused = server->scene->focused_view;
  bool pressed = state == WL_KEYBOARD_KEY_STATE_PRESSED;
  xkb_keysym_t keysym = pressed ? zns_switcher_get_keysym(key) : 0;

  if (self->searching) {
    if (pressed) zns_switcher_type(self, keysym);
    return;
  }
  if (shell->overview.mode == ZNS_OVERVIEW_BESIDE) {
    // the snapped window still has the keyboard: only these are for us
    if (pressed && zns_switcher_get_held() == 0) {
      if (zns_switcher_press(shell, keysym)) return;
      if (!zns_switcher_is_modifier(keysym)) zns_overview_close(shell, NULL);
    }
    wlr_seat_keyboard_send_key(grab->seat, time_msec, key, state);
    return;
  }
  if (focused) {
    struct zns_view *view;
    wl_list_for_each (view, &shell->view_list, link) {
      if (view->zn_view != focused || zns_desktop_is_app(view)) continue;
      // something is being typed into the bar meanwhile
      wlr_seat_keyboard_send_key(grab->seat, time_msec, key, state);
      return;
    }
  }
  if (!pressed || zns_switcher_press(shell, keysym)) return;
  struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(grab->seat);
  if (shell->overview.mode == ZNS_OVERVIEW_BROWSE &&
      !(wlr_keyboard_get_modifiers(keyboard) & (HELD | WLR_MODIFIER_CTRL)) &&
      xkb_keysym_to_utf32(keysym) > ' ') {
    zns_switcher_type(self, keysym);
    zns_switcher_search(shell);
  }
}

static void
zns_switcher_handle_enter(struct wlr_seat_keyboard_grab *grab,
    struct wlr_surface *surface, uint32_t keycodes[], size_t count,
    struct wlr_keyboard_modifiers *modifiers)
{
  wlr_seat_keyboard_enter(grab->seat, surface, keycodes, count, modifiers);
}

static void
zns_switcher_handle_clear_focus(struct wlr_seat_keyboard_grab *grab)
{
  wlr_seat_keyboard_clear_focus(grab->seat);
}

static void
zns_switcher_handle_seat_modifiers(struct wlr_seat_keyboard_grab *grab,
    struct wlr_keyboard_modifiers *modifiers)
{
  wlr_seat_keyboard_send_modifiers(grab->seat, modifiers);
}

static const struct wlr_keyboard_grab_interface keys_implementation = {
    .enter = zns_switcher_handle_enter,
    .clear_focus = zns_switcher_handle_clear_focus,
    .key = zns_switcher_handle_key,
    .modifiers = zns_switcher_handle_seat_modifiers,
};

static void
zns_switcher_release_keys(struct zns_switcher *self)
{
  struct wlr_seat *seat = zns_switcher_get_seat();
  if (seat->keyboard_state.grab == &self->keys)
    wlr_seat_keyboard_end_grab(seat);
}

void
zns_switcher_handle_open(struct zn_shell *shell)
{
  struct zns_switcher *self = &shell->switcher;
  self->searching = false;
  self->typed_count = 0;
  self->held =
      zns_switcher_is_open_while_held(shell) ? zns_switcher_get_held() : 0;
  self->keys.interface = &keys_implementation;
  wlr_seat_keyboard_start_grab(zns_switcher_get_seat(), &self->keys);
}

void
zns_switcher_handle_closed(struct zn_shell *shell)
{
  shell->switcher.held = 0;
  if (!shell->switcher.searching) zns_switcher_release_keys(&shell->switcher);
}

/* --- Alt+Tab and the like ------------------------------------------------- */

bool
zns_switcher_go(struct zn_shell *shell, enum zns_overview_mode mode, int step)
{
  struct zns_overview *overview = &shell->overview;
  if (zns_switcher_get_held() == 0) return false;
  if (zns_switcher_is_open_while_held(shell)) {
    if (mode == ZNS_OVERVIEW_GROUP && overview->mode == ZNS_OVERVIEW_APPS)
      zns_overview_step_within(shell, step);
    else
      zns_overview_step(shell, step, 0);
    return true;
  }
  zns_overview_close(shell, NULL);
  zns_overview_open(shell, mode);
  // it starts on the window in use: from there, one on or back
  if (step < 0 ||
      (overview->was_focused &&
          zns_overview_get_chosen(shell) ==
              zns_view_get_root(overview->was_focused)))
    zns_overview_step(shell, step, 0);
  return true;
}

void
zns_switcher_go_back(struct zn_shell *shell)
{
  struct zn_view *focused = zn_server_get_singleton()->scene->focused_view;
  struct zns_view *views[ZNS_OVERVIEW_MAX];
  zns_overview_close(shell, NULL);
  zns_desktop_note_used(shell);
  int count = zns_overview_collect(shell, ZNS_OVERVIEW_WINDOWS, views);
  for (int i = 0; i < count; i++) {
    struct zns_view *view = views[i], *each;
    bool in_use = false;  // it, or one of its dialogs
    wl_list_for_each (each, &shell->view_list, link) {
      if (each->zn_view == focused && zns_view_get_root(each) == view)
        in_use = true;
    }
    if (in_use) continue;
    zns_window_list_show(view);
    return;
  }
}

static void
zns_switcher_handle_tab(uint32_t time_msec, uint32_t key, void *data)
{
  UNUSED(time_msec);
  UNUSED(key);
  struct wlr_keyboard *keyboard =
      wlr_seat_get_keyboard(zns_switcher_get_seat());
  uint32_t held = wlr_keyboard_get_modifiers(keyboard);
  zns_switcher_go(data,
      held & WLR_MODIFIER_ALT ? ZNS_OVERVIEW_WINDOWS : ZNS_OVERVIEW_APPS,
      held & WLR_MODIFIER_SHIFT ? -1 : 1);
}

/** Alt or Super let go: that one. */
static void
zns_switcher_handle_modifiers(struct wl_listener *listener, void *data)
{
  struct zns_switcher *self =
      zn_container_of(listener, self, modifiers_listener);
  struct zn_shell *shell = zn_container_of(self, shell, switcher);
  uint32_t modifiers = *(uint32_t *)data;
  if (self->held == 0 || (modifiers & self->held)) return;
  zns_overview_close(shell, zns_overview_get_chosen(shell));
}

/* --- typing opens the launcher -------------------------------------------- */

/** The keyboard has a key for that character, in the layout in use. */
static bool
zns_switcher_find_key(
    xkb_keysym_t keysym, uint32_t *key, xkb_mod_mask_t *modifiers)
{
  struct wlr_keyboard *keyboard =
      wlr_seat_get_keyboard(zns_switcher_get_seat());
  if (keyboard == NULL || keyboard->keymap == NULL) return false;
  struct xkb_keymap *keymap = keyboard->keymap;
  xkb_layout_index_t layout =
      xkb_state_serialize_layout(keyboard->xkb_state, XKB_STATE_LAYOUT_EFFECTIVE);
  for (xkb_keycode_t code = xkb_keymap_min_keycode(keymap);
       code <= xkb_keymap_max_keycode(keymap); code++) {
    xkb_level_index_t levels =
        xkb_keymap_num_levels_for_key(keymap, code, layout);
    for (xkb_level_index_t level = 0; level < levels; level++) {
      const xkb_keysym_t *keysyms;
      if (xkb_keymap_key_get_syms_by_level(
              keymap, code, layout, level, &keysyms) != 1 ||
          keysyms[0] != keysym || code < 8)
        continue;
      *key = code - 8;
      return xkb_keymap_key_get_mods_for_level(
                 keymap, code, layout, level, modifiers, 1) > 0;
    }
  }
  return false;
}

static void
zns_switcher_end_search(struct zns_switcher *self)
{
  self->searching = false;
  if (self->search_timer) wl_event_source_timer_update(self->search_timer, 0);
  zns_switcher_release_keys(self);
}

void
zns_switcher_handle_launcher(struct zn_shell *shell)
{
  struct zns_switcher *self = &shell->switcher;
  struct wlr_seat *seat = zns_switcher_get_seat();
  struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(seat);
  zns_overview_close(shell, NULL);
  if (!self->searching) return;
  zns_switcher_end_search(self);
  uint32_t time_msec = zn_server_now_msec();
  for (int i = 0; i < self->typed_count; i++) {
    uint32_t key;
    struct wlr_keyboard_modifiers held = {0};
    if (!zns_switcher_find_key(self->typed[i], &key, &held.depressed)) continue;
    held.group = keyboard->modifiers.group;
    wlr_seat_keyboard_send_modifiers(seat, &held);
    wlr_seat_keyboard_send_key(
        seat, time_msec, key, WL_KEYBOARD_KEY_STATE_PRESSED);
    wlr_seat_keyboard_send_key(
        seat, time_msec, key, WL_KEYBOARD_KEY_STATE_RELEASED);
  }
  if (keyboard) wlr_seat_keyboard_send_modifiers(seat, &keyboard->modifiers);
  self->typed_count = 0;
}

static int
zns_switcher_handle_search_timer(void *data)
{
  struct zn_shell *shell = data;
  if (!shell->switcher.searching) return 0;
  zns_switcher_end_search(&shell->switcher);  // no launcher: back to work
  zns_desktop_schedule_focus_next(shell);
  return 0;
}

void
zns_switcher_search(struct zn_shell *shell)
{
  struct zns_switcher *self = &shell->switcher;
  if (self->searching || shell->home.view) return;
  if (!zns_overview_is_open(shell)) zns_switcher_handle_open(shell);
  self->searching = true;
  zns_overview_close(shell, NULL);
  wl_event_source_timer_update(self->search_timer, SEARCH_TIMEOUT_MS);
  zn_hook_run("home-toggle", NULL);
}

/* --- setting up ----------------------------------------------------------- */

void
zns_switcher_setup_keybindings(struct zn_shell *shell)
{
  struct zn_server *server = zn_server_get_singleton();
  struct zns_switcher *self = &shell->switcher;
  const uint32_t held[] = {WLR_MODIFIER_ALT,
      WLR_MODIFIER_ALT | WLR_MODIFIER_SHIFT, WLR_MODIFIER_LOGO,
      WLR_MODIFIER_LOGO | WLR_MODIFIER_SHIFT};
  for (size_t i = 0; i < sizeof held / sizeof held[0]; i++)
    zn_input_manager_add_key_binding(server->input_manager, KEY_TAB, held[i],
        zns_switcher_handle_tab, shell);
  self->modifiers_listener.notify = zns_switcher_handle_modifiers;
  wl_signal_add(&server->input_manager->events.modifiers,
      &self->modifiers_listener);
  self->search_timer = wl_event_loop_add_timer(
      server->loop, zns_switcher_handle_search_timer, shell);
}

void
zns_switcher_fini(struct zn_shell *shell)
{
  struct zns_switcher *self = &shell->switcher;
  if (self->modifiers_listener.notify == NULL) return;  // never set up
  wl_list_remove(&self->modifiers_listener.link);
  if (self->search_timer) wl_event_source_remove(self->search_timer);
}
