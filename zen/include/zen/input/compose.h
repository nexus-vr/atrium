#pragma once

#include <stdbool.h>
#include <xkbcommon/xkbcommon-compose.h>
#include <xkbcommon/xkbcommon.h>

struct wlr_text_input_v3;

/**
 * Dead keys and the compose key. Apps that tell the desktop about their text
 * boxes (GTK) leave these to it, as in GNOME. The accent shows in the text
 * box until the letter comes.
 */
struct zn_compose {
  struct xkb_compose_state *state;  // null until the first such key
  char shown[64];                   // what the text box shows of it
  bool dead_key;                    // it began with one, not with compose
  uint32_t held[8];                 // keys the app never heard of, 0: none
};

/**
 * @param text_input of the text box that has the keyboard, nullable
 * @param key evdev code
 * @return true if it belongs to such a sequence: the app doesn't get it
 */
bool zn_compose_notify_key(struct zn_compose *self,
    struct wlr_text_input_v3 *text_input, struct xkb_state *xkb_state,
    uint32_t key, bool pressed);

/** The text box went away in the middle of one. */
void zn_compose_reset(struct zn_compose *self);

void zn_compose_finish(struct zn_compose *self);
