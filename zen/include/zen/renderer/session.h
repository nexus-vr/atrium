#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <wayland-server-core.h>

#ifdef __cplusplus
extern "C" {
#endif

enum znr_xr_pointer_source {
  ZNR_XR_POINTER_SOURCE_NONE = 0,
  ZNR_XR_POINTER_SOURCE_CONTROLLER = 1,
  ZNR_XR_POINTER_SOURCE_HAND = 2,
};

enum znr_xr_button {
  ZNR_XR_BUTTON_A = 1 << 0,
  ZNR_XR_BUTTON_B = 1 << 1,
  ZNR_XR_BUTTON_X = 1 << 2,
  ZNR_XR_BUTTON_Y = 1 << 3,
  ZNR_XR_BUTTON_MENU = 1 << 4,
  ZNR_XR_BUTTON_THUMBSTICK = 1 << 5,
};

struct znr_xr_pose {
  float position[3];
  float orientation[4];  // x, y, z, w
};

struct znr_xr_pointer {
  bool active;
  enum znr_xr_pointer_source source;
  struct znr_xr_pose aim;  // -Z of the aim orientation points forward
  float select;            // trigger, or pinch strength for hands (0..1)
  float squeeze;           // grip (0..1)
  float thumbstick[2];
  uint32_t buttons;  // bit set of enum znr_xr_button
};

struct znr_xr_input_state {
  uint64_t sequence;
  struct znr_xr_pointer hands[2];  // 0: left, 1: right
  bool head_valid;
  struct znr_xr_pose head;
};

struct znr_session {
  struct {
    struct wl_signal disconnected;  // (NULL)
    struct wl_signal xr_input;      // (struct znr_xr_input_state *)
  } events;
};

void znr_session_destroy(struct znr_session *session);

#ifdef __cplusplus
}
#endif
