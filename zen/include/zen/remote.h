#pragma once

#include <znr-remote.h>

struct zn_peer;

/**
 * The headsets this PC can reach. Zen connects by itself when one shows up, and
 * again whenever the connection breaks.
 */
struct zn_remote {
  struct znr_remote *znr_remote;

  struct wl_list peer_list;  // zn_peer::link

  struct {
    struct wl_signal peer_list_changed;  // (NULL)
  } events;

  struct wl_listener new_peer_listener;
  struct wl_listener connected_listener;

  struct zn_peer *current;     // nullable: has the session, or had the last one
  struct zn_peer *connecting;  // nullable: hasn't answered yet

  struct wl_event_source *connect_timer;  // the next try
  int retries;                            // in a row
  int64_t connected_msec;                 // when the last session began
};

/** Connects to that one, in the background; it takes over from any other. */
void zn_remote_connect(struct zn_remote *self, struct zn_peer *peer);

/** The current peer's connection broke. */
void zn_remote_handle_session_lost(struct zn_remote *self);

struct zn_remote *zn_remote_create(struct wl_display *display);

void zn_remote_destroy(struct zn_remote *self);
