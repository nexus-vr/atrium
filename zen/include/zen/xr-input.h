#pragma once

#include <cglm/types.h>
#include <stdbool.h>
#include <stdint.h>
#include <wayland-server-core.h>

/**
 * Drives the VR ray from the headset's controllers or tracked hands.
 *
 * The mouse keeps working alongside: the controller only takes over the ray
 * when it actually moves, so a controller lying still never fights the mouse.
 *
 *                      controllers                 bare hands (thumb and ...)
 *   left click         trigger                     index finger
 *   right click        stick pressed in            middle finger
 *   scroll             stick                       ring finger, and move
 *   middle click       grip + stick pressed in
 *   Enter              B
 *   Escape             B held 0.4 s                little finger
 *   voice typing       A held
 *   launcher           X                           ring finger, palm to you
 *   overview           Y, or grip + stick up
 *   last window        grip + stick down
 *   workspaces         grip + stick left, right
 *   carry a window     grip + trigger, anywhere on it
 *   turn the room      grip, and turn
 *   slide the bar      grip on it, and turn
 *
 * A hand's pinches arrive as buttons: middle finger = stick, ring = A (with
 * the palm to the user X), little = B (zen-mirror, openxr-action-source.cc).
 * Recentering (left menu button, or holding the Meta button) is handled on
 * the headset itself.
 */
struct zn_xr_input {
  int active_hand;  // -1: none, 0: left, 1: right

  bool select_down[2];
  // each trigger's own state, kept across hand switches: only a fresh pull
  // (released -> pressed) hands the ray over, so a controller lying on its
  // trigger can't keep taking it back. The same for the other buttons that
  // act where the hand points.
  bool trigger_held[2];
  bool other_held[2];
  bool trigger_known[2];
  uint32_t stick_button[2];  // the click the pressed stick is; 0: not pressed
  bool stick_spent[2];       // made a step: nothing more until let go
  bool home_down;            // launcher
  bool overview_down;
  bool dictate_down;  // A on the right controller: hold to talk
  bool enter_down;    // B on the right controller: Enter, held: Escape
  bool enter_spent;   // held long enough to have been Escape
  uint32_t enter_msec;
  bool escape_down;   // a hand's little finger

  // Grip: hold it and turn or sweep the controller to spin the workspace, or
  // use the stick or the trigger with it
  bool grip_down[2];
  bool grip_used;     // with the stick or trigger: no turning until it opens
  bool spinning;      // turned far enough to mean it
  int spin_hand;      // -1: no grip that can turn the room
  int bar_hand;       // -1: not holding the top bar (grip on the bar)
  float spin_last_yaw;
  vec3 spin_pivot;    // the user's head when the grip went down
  bool carrying;      // the trigger was pulled with the grip

  bool has_applied;
  vec3 applied_origin;
  vec3 applied_direction;

  // After a press the ray stays put while the hand only shakes
  bool steady;
  uint32_t press_msec;

  // Thumb and ring finger: the point ahead of the hand that pulls the page
  bool hand_scrolling;
  vec3 scroll_point;

  bool has_smoothed;
  vec3 smoothed_origin;
  vec3 smoothed_direction;

  uint32_t last_scroll_msec;

  // latest head pose from the headset, in world coordinates
  bool has_head;
  vec3 head_position;
  versor head_rotation;

  // where the head was when it last counted as activity (see zen/server.h)
  bool has_activity_head;
  vec3 activity_head_position;
  versor activity_head_rotation;

  struct wl_listener session_created_listener;
  struct wl_listener session_destroyed_listener;
  struct wl_listener xr_input_listener;
};

/**
 * @return false when no headset is streaming its pose
 */
bool zn_xr_input_get_head_pose(
    struct zn_xr_input *self, vec3 position, versor rotation);

struct zn_xr_input *zn_xr_input_create(void);

void zn_xr_input_destroy(struct zn_xr_input *self);
