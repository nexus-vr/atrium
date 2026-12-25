#pragma once

#include <cglm/types.h>
#include <stdbool.h>
#include <stdint.h>

/**
 * Settings > Accessibility > Pointing and Clicking, for controllers, hands and
 * the mouse. Hold the pointer still, and a ring fills around its dot, then it
 * clicks. Hold the trigger or button without moving, and that is a right click.
 */
struct zn_click_assist_settings {
  uint32_t still_msec;  // a click after so long; 0: never
  uint32_t held_msec;   // a right click after so long; 0: never
  float still_distance;  // moves shorter than that are none, in meters, 1 m away
};

enum zn_click_assist_click {
  ZN_CLICK_ASSIST_SINGLE,
  ZN_CLICK_ASSIST_DOUBLE,
  ZN_CLICK_ASSIST_RIGHT,
  ZN_CLICK_ASSIST_DRAG,  // the next one lets go
};

/** How what moves the pointer sends a button (BTN_LEFT, ...). */
typedef void (*zn_click_assist_send_t)(uint32_t button, bool pressed);

void zn_click_assist_set(const struct zn_click_assist_settings *settings);

/** What holding still does the next time; after that it is a click again. */
void zn_click_assist_set_next(enum zn_click_assist_click click);

/**
 * Before the pointer moves.
 * @param point where to, 1 m away; compared with where it was
 * @return true if it is to stay: the button is held, maybe for a right click
 */
bool zn_click_assist_note_motion(vec3 point, zn_click_assist_send_t send);

/**
 * Before a button is sent.
 * @param may_wait false: apps hear of it at once in any case
 * @return true if it is not to be sent, or has been
 */
bool zn_click_assist_note_button(uint32_t button, bool pressed, bool may_wait,
    zn_click_assist_send_t send);

/** The hand is gone. */
void zn_click_assist_stop(void);
