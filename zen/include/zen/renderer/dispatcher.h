#pragma once

#include <stdint.h>
#include <wayland-server-core.h>

#ifdef __cplusplus
extern "C" {
#endif

struct znr_dispatcher {
  struct {
    struct wl_signal frame;  // (NULL)
  } events;
};

/** How many messages are still on their way to the headset. */
uint32_t znr_dispatcher_get_pending(struct znr_dispatcher *self);

void znr_dispatcher_destroy(struct znr_dispatcher *self);

#ifdef __cplusplus
}
#endif
