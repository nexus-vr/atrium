#pragma once

#include <wayland-server-core.h>
#include <zen/renderer/dispatcher.h>
#include <zen/renderer/session.h>

#ifdef __cplusplus
extern "C" {
#endif

struct znr_remote_peer {
  char *host;  // null-terminated ip address string
  bool wired;

  struct {
    struct wl_signal destroy;  // (NULL)
  } events;
};

struct znr_remote {
  struct {
    struct wl_signal new_peer;   // (struct znr_remote_peer *)
    struct wl_signal connected;  // (struct znr_session *), NULL: it failed
  } events;
};

struct znr_dispatcher *znr_remote_create_dispatcher(
    struct znr_remote *self, struct znr_session *session);

/**
 * Connects in the background: a headset may take seconds to answer. Then
 * `events.connected` tells, unless this was called again in the meantime.
 *
 * It takes the place of any session the headset still has. After a broken
 * connection it has the old one, and so doesn't show up as a peer: this is the
 * only way back.
 *
 * @param host a peer's; NULL to give up what is under way
 */
void znr_remote_connect(struct znr_remote *self, const char *host, bool wired);

struct znr_remote *znr_remote_create(struct wl_display *display);

void znr_remote_destroy(struct znr_remote *self);

#ifdef __cplusplus
}
#endif
