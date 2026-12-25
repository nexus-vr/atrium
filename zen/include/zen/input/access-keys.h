#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <wayland-server-core.h>
#include <wlr/types/wlr_keyboard.h>
#include <xkbcommon/xkbcommon.h>

struct zn_keyboard;

/**
 * Settings > Accessibility > Typing, for the PC's own keyboards. The desktop
 * service sends it (control word "keys"); all is off until then.
 */
struct zn_access_settings {
  // Shift, then a: "A". Shift twice: it stays, a third time: it is over. Super
  // twice opens the launcher.
  bool sticky;
  bool sticky_ends;  // ... when two such keys are held at once
  // a key counts once it has been held this long; 0: at once
  uint32_t slow_msec;
  // the same key again within this time is a mistake; 0: never
  uint32_t bounce_msec;
  // the keypad moves the pointer while Num Lock is off, up to so many pixels a
  // second; 0: it doesn't
  uint32_t mouse_speed;
  uint32_t mouse_wait_msec;   // held this long it goes on moving
  uint32_t mouse_accel_msec;  // and gets to that speed in this time
  // five times Shift switches sticky keys on or off, Shift held for 8 seconds
  // slow keys: hook "shortcut" with "a11y-keys:sticky" or "a11y-keys:slow"
  bool by_shift;

  struct {
    bool sticky, slow_pressed, slow_accepted, slow_refused, bounce;
  } beep;  // hook "bell"
};

/** What a keyboard needs for it. */
struct zn_access_keys {
  struct wl_list held_back;  // zn_held_back_key::link
  bool accepting;            // a slow key comes again: now it counts

  uint32_t released_key, released_msec;  // the last one (bounce keys)

  // sticky keys: what holds for the next key, and what stays
  xkb_mod_mask_t latched, locked;
  xkb_mod_mask_t set_latched, set_locked;  // as the keyboard has them

  int shift_count;
  uint32_t shift_msec;
  struct wl_event_source *shift_timer;
};

/** Settings for all keyboards. */
struct zn_access_settings *zn_access_keys_get_settings(void);

/** After a change to them. */
void zn_access_keys_settings_changed(void);

/**
 * Sees every key first.
 * @return true if it doesn't count, or not yet
 */
bool zn_access_keys_hold_back(
    struct zn_keyboard *keyboard, struct wlr_event_keyboard_key *event);

/** After a key has done what it does. */
void zn_access_keys_stick(
    struct zn_keyboard *keyboard, struct wlr_event_keyboard_key *event);

/**
 * Super has been tapped.
 * @return true if that is for the next key, not for the launcher
 */
bool zn_access_keys_stick_super(struct zn_keyboard *keyboard);

/**
 * Brings the keyboard's modifiers in line with sticky keys.
 * @return true if there was something to do: apps have heard of it
 */
bool zn_access_keys_apply(struct zn_keyboard *keyboard);

void zn_access_keys_init(struct zn_keyboard *keyboard);

void zn_access_keys_fini(struct zn_keyboard *keyboard);
