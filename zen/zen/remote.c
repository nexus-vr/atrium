#include "zen/remote.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <zen-common.h>

#include "zen/appearance/system.h"
#include "zen/peer.h"
#include "zen/server.h"

// How long a headset seen over Wi-Fi waits for its USB route (adb forward,
// probed every second) before Zen settles for Wi-Fi.
#define WIRELESS_FALLBACK_MSEC 3000

// After a connection broke or didn't come about it is tried again, each time
// after twice as long. A session that lasted this long went well: then it
// starts with a second again. (One that is dead from the start ends in 5 s.)
#define RETRY_MSEC 1000
#define RETRY_MAX_MSEC 5000
#define LASTING_SESSION_MSEC 10000

static bool
zn_remote_is_connected(struct zn_remote *self)
{
  return self->current && self->current->session;
}

/**
 * USB (adb forward) beats Wi-Fi: it is much faster and steadier. If no headset
 * shows up there is still the last one: when a connection breaks, its app isn't
 * told, and as long as it believes in the old session it says it is busy.
 */
static struct zn_peer *
zn_remote_choose_peer(struct zn_remote *self)
{
  struct zn_peer *peer, *choice = NULL;
  wl_list_for_each (peer, &self->peer_list, link) {
    if (!peer->znr_remote_peer) continue;
    if (!choice || (peer->wired && !choice->wired)) choice = peer;
  }
  return choice ? choice : self->current;
}

static int
zn_remote_handle_connect_timer(void *data)
{
  struct zn_remote *self = data;
  struct zn_peer *peer = zn_remote_choose_peer(self);
  if (peer && !self->connecting && !zn_remote_is_connected(self))
    zn_remote_connect(self, peer);
  return 0;
}

static void
zn_remote_connect_later(struct zn_remote *self)
{
  struct zn_peer *peer = zn_remote_choose_peer(self);
  int msec = RETRY_MSEC << self->retries;
  if (msec < RETRY_MAX_MSEC) {
    self->retries++;
  } else {
    msec = RETRY_MAX_MSEC;
  }
  if (peer && !peer->wired && msec < WIRELESS_FALLBACK_MSEC)
    msec = WIRELESS_FALLBACK_MSEC;
  wl_event_source_timer_update(self->connect_timer, msec);
}

void
zn_remote_connect(struct zn_remote *self, struct zn_peer *peer)
{
  struct zn_peer *previous = self->connecting;
  self->connecting = peer;
  if (previous) zn_peer_destroy_if_unused(previous);

  znr_remote_connect(self->znr_remote, peer->host, peer->wired);
}

static void
zn_remote_handle_connected(struct wl_listener *listener, void *data)
{
  struct zn_remote *self = zn_container_of(listener, self, connected_listener);
  struct zn_server *server = zn_server_get_singleton();
  struct znr_session *session = data;
  struct zn_peer *peer = self->connecting, *previous = self->current;
  self->connecting = NULL;

  if (session == NULL) {
    zn_peer_destroy_if_unused(peer);
    zn_remote_connect_later(self);
    return;
  }

  self->current = peer;
  self->connected_msec = zn_server_now_msec();
  if (previous) {
    zn_peer_release_session(previous);
    zn_peer_destroy_if_unused(previous);
  }

  zn_peer_set_session(peer, session);
  zna_system_set_current_session(server->appearance_system, session);
  zn_info("Connected to the headset automatically (%s, %s)",
      peer->wired ? "USB" : "Wi-Fi", peer->host);
}

void
zn_remote_handle_session_lost(struct zn_remote *self)
{
  if (zn_server_now_msec() - self->connected_msec > LASTING_SESSION_MSEC)
    self->retries = 0;
  if (!self->connecting) zn_remote_connect_later(self);
}

/** Tests (tests/headset.py) say here that the headset is their stand-in. */
static bool
zn_remote_test_headset_is_worn(void)
{
  const char *runtime_dir = getenv("XDG_RUNTIME_DIR");
  char path[PATH_MAX];
  snprintf(
      path, sizeof path, "%s/zen-test-headset", runtime_dir ? runtime_dir : "");
  return access(path, F_OK) == 0;
}

static void
zn_remote_handle_new_peer(struct wl_listener *listener, void *data)
{
  struct zn_remote *self = zn_container_of(listener, self, new_peer_listener);
  struct znr_remote_peer *znr_remote_peer = data;

  struct zn_peer *peer = zn_peer_create(znr_remote_peer);
  if (peer == NULL) {
    zn_error("Failed to create a zn_peer");
    return;
  }

  wl_list_insert(&self->peer_list, &peer->link);

  wl_signal_emit(&self->events.peer_list_changed, NULL);

  if (getenv("ZEN_TEST_IMMERSIVE") && !zn_remote_test_headset_is_worn())
    return;  // never takes the headset

  // Connect to the headset as soon as Zen Mirror shows up (what VR > Connect
  // does). A USB route replaces a Wi-Fi connection, and Wi-Fi is used only if
  // no USB route shows up for a few seconds.
  self->retries = 0;
  if (peer->wired) {
    if (!zn_remote_is_connected(self) || !self->current->wired)
      zn_remote_connect(self, peer);
  } else if (!zn_remote_is_connected(self) && !self->connecting) {
    zn_remote_connect_later(self);
  }
}

struct zn_remote *
zn_remote_create(struct wl_display *display)
{
  struct zn_remote *self;

  self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    goto err;
  }

  self->znr_remote = znr_remote_create(display);
  if (self->znr_remote == NULL) {
    zn_error("Failed to create a znr_remote");
    goto err_free;
  }

  self->new_peer_listener.notify = zn_remote_handle_new_peer;
  wl_signal_add(&self->znr_remote->events.new_peer, &self->new_peer_listener);

  self->connected_listener.notify = zn_remote_handle_connected;
  wl_signal_add(
      &self->znr_remote->events.connected, &self->connected_listener);

  wl_list_init(&self->peer_list);
  wl_signal_init(&self->events.peer_list_changed);

  self->connect_timer = wl_event_loop_add_timer(
      wl_display_get_event_loop(display), zn_remote_handle_connect_timer, self);

  return self;

err_free:
  free(self);

err:
  return NULL;
}

void
zn_remote_destroy(struct zn_remote *self)
{
  wl_event_source_remove(self->connect_timer);
  wl_list_remove(&self->new_peer_listener.link);
  wl_list_remove(&self->connected_listener.link);
  wl_list_remove(&self->peer_list);
  wl_list_remove(&self->events.peer_list_changed.listener_list);
  znr_remote_destroy(self->znr_remote);
  free(self);
}
