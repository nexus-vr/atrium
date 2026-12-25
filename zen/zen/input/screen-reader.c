#include "zen/input/screen-reader.h"

#include <linux/input-event-codes.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <systemd/sd-bus.h>
#include <wlr/types/wlr_keyboard.h>
#include <xkbcommon/xkbcommon.h>

#include "../protocols/picture.h"
#include "zen-common.h"
#include "zen/board.h"
#include "zen/cursor.h"
#include "zen/scene.h"
#include "zen/screen/xwayland.h"
#include "zen/server.h"
#include "zen/view.h"

#define MANAGER "org.freedesktop.a11y.Manager"
#define MANAGER_PATH "/org/freedesktop/a11y/Manager"
#define MONITOR "org.freedesktop.a11y.KeyboardMonitor"
#define LOCATOR "org.freedesktop.a11y.PointerLocator"
#define SCREEN_READER "org.gnome.Orca.KeyboardMonitor"

#define REAL_MODIFIERS 0xff  // Shift ... Mod5; Orca adds bits of its own
#define TWICE_MSEC 400

struct keystroke {
  uint32_t keysym, modifiers;
};

static struct {
  sd_bus *bus;  // nullable: there is no D-Bus
  struct wl_event_source *source;
  char screen_reader[64];  // its unique name on the bus

  // what it asked for
  bool watches, grabs_all;
  struct wl_array modifiers;   // uint32_t: these keys, and all others with them
  struct wl_array keystrokes;  // struct keystroke

  bool taken[KEY_CNT];  // these are down, and nobody else knows
  uint32_t held;        // the one of `modifiers` that is down, or 0
  uint32_t last;        // it was pressed alone at last_msec: twice is for apps
  uint32_t last_msec;

  bool follows;  // it wants to know when the pointer moves next
} reader;

/* --- keys ------------------------------------------------------------------- */

static bool
is_modifier(uint32_t keysym)
{
  uint32_t *each;
  wl_array_for_each (each, &reader.modifiers) {
    if (*each == keysym) return true;
  }
  return false;
}

static bool
is_keystroke(uint32_t keysym, uint32_t modifiers)
{
  struct keystroke *each;
  wl_array_for_each (each, &reader.keystrokes) {
    if (each->modifiers == modifiers &&
        xkb_keysym_to_lower(each->keysym) == xkb_keysym_to_lower(keysym))
      return true;
  }
  return false;
}

/** Whether a key that goes down is for the screen reader. */
static bool
takes(uint32_t keysym, uint32_t modifiers, uint32_t time_msec)
{
  if (reader.grabs_all) return true;
  if (!is_modifier(keysym)) {
    reader.last = 0;
    return reader.held || is_keystroke(keysym, modifiers);
  }
  if (reader.last == keysym && time_msec - reader.last_msec < TWICE_MSEC) {
    reader.last = 0;
    return false;
  }
  reader.held = reader.last = keysym;
  reader.last_msec = time_msec;
  return true;
}

static void process_bus(void);

bool
zn_screen_reader_take_key(
    struct wlr_keyboard *keyboard, struct wlr_event_keyboard_key *event)
{
  uint32_t key = event->keycode;
  bool pressed = event->state == WL_KEYBOARD_KEY_STATE_PRESSED;
  if (key >= KEY_CNT || keyboard->xkb_state == NULL) return false;
  if (zn_server_get_singleton()->screen_locked ||
      (!reader.watches && !reader.grabs_all && reader.modifiers.size == 0 &&
          reader.keystrokes.size == 0)) {
    if (pressed || !reader.taken[key]) return false;
    reader.taken[key] = false;  // it went down before
    return true;
  }

  uint32_t keysym = xkb_state_key_get_one_sym(keyboard->xkb_state, key + 8);
  uint32_t modifiers = xkb_state_serialize_mods(
      keyboard->xkb_state, XKB_STATE_MODS_EFFECTIVE);
  bool taken = pressed ? takes(keysym, modifiers & REAL_MODIFIERS,
                             event->time_msec)
                       : reader.taken[key];
  reader.taken[key] = pressed && taken;
  if (!pressed && keysym == reader.held) reader.held = 0;
  // Shift, Ctrl, ... count for it, too, but Caps Lock doesn't lock
  if (taken && (keysym == XKB_KEY_Caps_Lock || keysym == XKB_KEY_Num_Lock ||
                   keysym == XKB_KEY_Scroll_Lock))
    event->update_state = false;

  if (taken || reader.watches) {
    sd_bus_message *signal = NULL;
    if (sd_bus_message_new_signal(
            reader.bus, &signal, MANAGER_PATH, MONITOR, "KeyEvent") >= 0 &&
        sd_bus_message_append(signal, "buuuq", !pressed, modifiers, keysym,
            xkb_state_key_get_utf32(keyboard->xkb_state, key + 8),
            (uint16_t)(key + 8)) >= 0)
      sd_bus_send_to(reader.bus, signal, reader.screen_reader, NULL);
    sd_bus_message_unref(signal);
    process_bus();
  }
  return taken;
}

void
zn_screen_reader_note_motion(void)
{
  if (!reader.follows) return;
  reader.follows = false;  // until it has asked again
  sd_bus_message *signal = NULL;
  if (sd_bus_message_new_signal(reader.bus, &signal, MANAGER_PATH, LOCATOR,
          "PointerPositionChanged") >= 0)
    sd_bus_send_to(reader.bus, signal, reader.screen_reader, NULL);
  sd_bus_message_unref(signal);
  process_bus();
}

/* --- D-Bus ------------------------------------------------------------------- */

static int
answer(sd_bus_message *message, void *data, sd_bus_error *error)
{
  UNUSED(data);
  const char *sender = sd_bus_message_get_sender(message);
  const char *member = sd_bus_message_get_member(message);
  if (sender == NULL || strcmp(sender, reader.screen_reader) != 0)
    return sd_bus_error_set(
        error, SD_BUS_ERROR_ACCESS_DENIED, "Only for the screen reader");

  if (strcmp(member, "WatchKeyboard") == 0) {
    reader.watches = true;
  } else if (strcmp(member, "UnwatchKeyboard") == 0) {
    reader.watches = false;
  } else if (strcmp(member, "GrabKeyboard") == 0) {
    reader.grabs_all = true;
  } else if (strcmp(member, "UngrabKeyboard") == 0) {
    reader.grabs_all = false;
  } else {  // SetKeyGrabs
    const void *modifiers;
    size_t size;
    struct keystroke each, *kept;
    int r = sd_bus_message_read_array(message, 'u', &modifiers, &size);
    if (r < 0) return r;
    reader.modifiers.size = reader.keystrokes.size = 0;
    void *room = wl_array_add(&reader.modifiers, size);
    if (room && size > 0) memcpy(room, modifiers, size);
    r = sd_bus_message_enter_container(message, 'a', "(uu)");
    if (r < 0) return r;
    while ((r = sd_bus_message_read(
                message, "(uu)", &each.keysym, &each.modifiers)) > 0) {
      kept = wl_array_add(&reader.keystrokes, sizeof *kept);
      if (kept) *kept = each;
    }
    if (r < 0) return r;
  }
  return sd_bus_reply_method_return(message, "");
}

/** Which app the pointer is on, and where in its window. */
static int
locate(sd_bus_message *message, void *data, sd_bus_error *error)
{
  UNUSED(data);
  struct zn_server *server = zn_server_get_singleton();
  struct zn_cursor *cursor = server->scene->cursor;
  struct zn_view *view = NULL;
  const char *sender = sd_bus_message_get_sender(message);
  if (sender == NULL || strcmp(sender, reader.screen_reader) != 0)
    return sd_bus_error_set(
        error, SD_BUS_ERROR_ACCESS_DENIED, "Only for the screen reader");
  reader.follows = true;
  if (cursor->board && !server->screen_locked)
    zn_board_get_surface_at(
        cursor->board, cursor->x, cursor->y, NULL, NULL, &view);
  if (view == NULL)  // the desktop's own; an error would end it for good
    return sd_bus_reply_method_return(message, "a{sv}dd", 0, 0., 0.);

  struct wlr_fbox box;
  int pid;
  uint32_t xid;
  if (!zn_xwayland_view_get_x11(view, &pid, &xid))
    wl_client_get_credentials(
        wl_resource_get_client(view->surface->resource), &pid, NULL, NULL);
  zn_view_get_surface_fbox(view, &box);
  const char *name, *path;
  if (zn_gtk_surface_get_a11y(view->surface, &name, &path) &&
      sd_bus_object_path_is_valid(path))
    return sd_bus_reply_method_return(message, "a{sv}dd", 3, "pid", "i", pid,
        "app-dbus-name", "s", name, "toplevel-object-path", "o", path,
        cursor->x - box.x, cursor->y - box.y);
  return sd_bus_reply_method_return(message, "a{sv}dd", 1, "pid", "i", pid,
      cursor->x - box.x, cursor->y - box.y);
}

static const sd_bus_vtable locator_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD(
        "QueryPointer", "", "a{sv}dd", locate, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("PointerPositionChanged", "", 0),
    SD_BUS_VTABLE_END,
};

static const sd_bus_vtable vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD(
        "WatchKeyboard", "", "", answer, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD(
        "UnwatchKeyboard", "", "", answer, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GrabKeyboard", "", "", answer, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD(
        "UngrabKeyboard", "", "", answer, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD(
        "SetKeyGrabs", "aua(uu)", "", answer, SD_BUS_VTABLE_UNPRIVILEGED),
    // released, state, keysym, unichar, keycode
    SD_BUS_SIGNAL("KeyEvent", "buuuq", 0),
    SD_BUS_VTABLE_END,
};

static void
forget_wishes(void)
{
  reader.watches = reader.grabs_all = reader.follows = false;
  reader.modifiers.size = reader.keystrokes.size = 0;
  reader.held = reader.last = 0;
}

/** Another screen reader, or none. */
static int
handle_owner_changed(sd_bus_message *message, void *data, sd_bus_error *error)
{
  UNUSED(data);
  UNUSED(error);
  const char *owner = "";
  sd_bus_message_read(message, "sss", NULL, NULL, &owner);
  snprintf(reader.screen_reader, sizeof reader.screen_reader, "%s", owner);
  forget_wishes();
  return 0;
}

/** Without waiting: what has come, and what is still to be sent. */
static void
process_bus(void)
{
  int r;
  while ((r = sd_bus_process(reader.bus, NULL)) > 0) {
  }
  if (r < 0) {  // the bus is gone, and so is the screen reader
    wl_event_source_remove(reader.source);
    reader.bus = sd_bus_close_unref(reader.bus);
    forget_wishes();
    return;
  }
  int events = sd_bus_get_events(reader.bus);
  wl_event_source_fd_update(reader.source,
      WL_EVENT_READABLE | (events & POLLOUT ? WL_EVENT_WRITABLE : 0));
}

static int
handle_bus(int fd, uint32_t mask, void *data)
{
  UNUSED(fd);
  UNUSED(mask);
  UNUSED(data);
  process_bus();
  return 0;
}

void
zn_screen_reader_init(struct wl_display *display)
{
  if (sd_bus_open_user(&reader.bus) < 0) {
    zn_warn("No D-Bus: a screen reader gets no keys");
    return;
  }
  wl_array_init(&reader.modifiers);
  wl_array_init(&reader.keystrokes);
  sd_bus_add_object_vtable(
      reader.bus, NULL, MANAGER_PATH, MONITOR, vtable, NULL);
  sd_bus_add_object_vtable(
      reader.bus, NULL, MANAGER_PATH, LOCATOR, locator_vtable, NULL);
  sd_bus_add_match_async(reader.bus, NULL,
      "type='signal',sender='org.freedesktop.DBus',"
      "member='NameOwnerChanged',arg0='" SCREEN_READER "'",
      handle_owner_changed, NULL, NULL);
  sd_bus_request_name_async(reader.bus, NULL, MANAGER, 0, NULL, NULL);
  reader.source = wl_event_loop_add_fd(wl_display_get_event_loop(display),
      sd_bus_get_fd(reader.bus), WL_EVENT_READABLE | WL_EVENT_WRITABLE,
      handle_bus, NULL);
}
