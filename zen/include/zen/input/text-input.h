#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <wayland-server-core.h>

#include "zen/input/compose.h"
#include "zen/input/input-method.h"

struct wlr_text_input_manager_v3;
struct zn_view;

/**
 * Text boxes. Apps say by the text input protocol when one of theirs has the
 * keyboard and what it is for; zen-text-input.json in $XDG_RUNTIME_DIR hands
 * that on to the on-screen keyboard. What is typed is never in it.
 *
 *   active   a text box has the keyboard and its app says so (X11 apps and
 *            many Electron ones never do)
 *   window   the window with the keyboard (its id in zen-windows.json), or 0
 *   kind     text, password, pin, number, digits, phone, email, url, terminal
 *   asked    goes up when a text box is clicked by controller or hand
 *   click    goes up with each such click, whatever it lands on
 *   clicked  the window it landed in, or 0
 *   at       where in that window: [x, y] in its pixels
 *   keys     a real keyboard is in use: clicks don't count until 10 seconds
 *            after its last key
 */
struct zn_text_input_relay {
  struct wlr_text_input_manager_v3 *manager;
  struct wl_list text_inputs;  // zn_text_input::link

  uint32_t asked, click;
  unsigned long clicked;
  int click_x, click_y;
  bool click_answered;  // a text box has reacted to the last click
  int64_t click_msec;
  bool keys;
  int64_t key_msec;

  struct zn_input_method input_method;
  struct zn_compose compose;

  char *last;  // what the file holds
  struct wl_event_source *publish_source;  // nullable: nothing new to write
  struct wl_event_source *quiet_source;

  struct wl_listener new_text_input_listener;
  struct wl_listener focus_change_listener;
};

/** The trigger was pulled, or fingers pinched, on something. */
void zn_text_input_relay_note_click(struct zn_text_input_relay *self);

/** A key of a real keyboard was pressed. */
void zn_text_input_relay_note_key(struct zn_text_input_relay *self);

/** The input method hears of another text box or another text. */
void zn_text_input_relay_tell_input_method(struct zn_text_input_relay *self);

/** A key on its way to the app. True if it is part of an accent or other
 * character that this puts together: then the app doesn't get it. */
bool zn_text_input_relay_take_key(struct zn_text_input_relay *self,
    struct xkb_state *xkb_state, uint32_t key, bool pressed);

/** Its id in zen-windows.json; 0 if it has none (zns/src/verbs-input.c). */
unsigned long zn_text_input_window_id(struct zn_view *view);

struct zn_text_input_relay *zn_text_input_relay_create(
    struct wl_display *display);

void zn_text_input_relay_destroy(struct zn_text_input_relay *self);
