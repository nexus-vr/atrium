#pragma once

#include <znr-remote.h>

struct zn_peer {
  struct znr_remote_peer *znr_remote_peer;
  char *host;
  bool wired;

  // nonnull when the peer has the session
  struct znr_session *session;

  struct wl_listener znr_remote_peer_destroy_listener;
  struct wl_listener znr_session_disconnected_listener;

  struct wl_list link;  // zn_remote::peer_list

  struct {
    struct wl_signal new_session;  // (NULL)
  } events;
};

struct zn_peer *zn_peer_create(struct znr_remote_peer *znr_remote_peer);

/** Lets go of the session, without destroying it. */
void zn_peer_release_session(struct zn_peer *self);

/** Frees it if the headset is gone, unless zn_remote still wants it back. */
void zn_peer_destroy_if_unused(struct zn_peer *self);

void zn_peer_set_session(struct zn_peer *self, struct znr_session *session);
