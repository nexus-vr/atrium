#include <commit-timing-v1-protocol.h>
#include <fifo-v1-protocol.h>
#include <poll.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_surface.h>
#include <zen-common.h>

#include "picture.h"
#include "zen/server.h"

#define SURFACE_COMMIT 6  // wl_surface.commit, by its place in wayland.xml

#define NSEC_PER_MSEC 1000000

// A window that isn't shown has no frames; its app goes on this slowly
#define HIDDEN_MSEC 1000

// Pictures are sent to the headset at once, not when a frame begins: one that
// just went is not seen by its end
#define HALF_A_FRAME_MSEC 8

/**
 * A commit that isn't to be seen yet; wlroots keeps it, and those after it.
 *
 * An app commits a picture when it has asked the graphics card for it, not when
 * the card has drawn it. Zen reads pictures at once, to send them to the
 * headset, and found nothing there yet: windows flashed while they were
 * resized, the more the busier the card. Such a commit waits for its picture.
 *
 * Others wait for a time the app has set (wp_commit_timing_v1), or until the
 * one before was shown (wp_fifo_v1): films and games send pictures ahead.
 */
struct zn_held_commit {
  struct wlr_surface *surface;
  uint32_t seq;
  struct wlr_dmabuf_attributes picture;  // the commit keeps it open
  struct wl_event_source *source;
  struct wl_listener surface_destroy_listener;
};

/** What an app wants for the commits of one surface. */
struct zn_paced_surface {
  struct wlr_surface *surface;
  struct wl_resource *fifo, *timer;  // nullable
  struct wl_list link;               // paced_surface_list

  // for the next commit
  bool sets_barrier, waits;
  int64_t not_before_nsec;  // 0: at once

  bool barrier;                // the last one to set it wasn't shown yet
  int64_t barrier_msec;        // since when
  bool shown;                  // it was, in this frame
  struct wl_list commit_list;  // zn_fifo_commit.link: not applied, oldest first
  struct wl_event_source *hidden_timer;

  struct wl_listener commit_listener;
  struct wl_listener destroy_listener;
};

struct zn_fifo_commit {
  uint32_t seq;
  bool sets_barrier, waits;
  struct wl_list link;
};

static struct wl_list paced_surface_list;

/* --- held until something happens ------------------------------------------ */

/** @return a part of it the card is still drawing, or -1 */
static int
zn_find_unfinished(struct wlr_dmabuf_attributes *picture)
{
  for (int i = 0; i < picture->n_planes; i++) {
    struct pollfd plane = {.fd = picture->fd[i], .events = POLLIN};
    if (poll(&plane, 1, 0) == 0) return plane.fd;
  }
  return -1;
}

static struct wl_event_loop *
get_loop(struct wlr_surface *surface)
{
  return wl_display_get_event_loop(
      wl_client_get_display(wl_resource_get_client(surface->resource)));
}

static void
zn_held_commit_destroy(struct zn_held_commit *self)
{
  if (self->source) wl_event_source_remove(self->source);
  wl_list_remove(&self->surface_destroy_listener.link);
  free(self);
}

static void
zn_held_commit_handle_surface_destroy(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_held_commit *self =
      zn_container_of(listener, self, surface_destroy_listener);
  zn_held_commit_destroy(self);
}

/** The surface's next commit; the caller sets what it waits for. */
static struct zn_held_commit *
zn_held_commit_create(struct wlr_surface *surface)
{
  struct zn_held_commit *self = zalloc(sizeof *self);
  if (self == NULL) return NULL;
  self->surface = surface;
  self->seq = wlr_surface_lock_pending(surface);
  self->surface_destroy_listener.notify =
      zn_held_commit_handle_surface_destroy;
  wl_signal_add(&surface->events.destroy, &self->surface_destroy_listener);
  return self;
}

static int
zn_held_commit_release(void *data)
{
  struct zn_held_commit *self = data;
  struct wlr_surface *surface = self->surface;
  uint32_t seq = self->seq;
  zn_held_commit_destroy(self);
  wlr_surface_unlock_cached(surface, seq);
  return 0;
}

static int
zn_held_commit_handle_drawn(int fd, uint32_t mask, void *data)
{
  UNUSED(fd);
  UNUSED(mask);
  struct zn_held_commit *self = data;
  int unfinished = zn_find_unfinished(&self->picture);
  if (unfinished < 0) return zn_held_commit_release(self);

  if (self->source) wl_event_source_remove(self->source);
  self->source = wl_event_loop_add_fd(get_loop(self->surface), unfinished,
      WL_EVENT_READABLE, zn_held_commit_handle_drawn, self);
  return self->source ? 0 : zn_held_commit_release(self);
}

/* --- a commit is about to be made ------------------------------------------ */

static struct zn_paced_surface *
zn_paced_surface_find(struct wlr_surface *surface)
{
  struct zn_paced_surface *self;
  wl_list_for_each (self, &paced_surface_list, link) {
    if (self->surface == surface) return self;
  }
  return NULL;
}

/** Then it is shown together with its parent. */
static bool
is_synchronized(struct wlr_surface *surface)
{
  while (surface && wlr_surface_is_subsurface(surface)) {
    struct wlr_subsurface *subsurface = wlr_subsurface_from_wlr_surface(surface);
    if (subsurface == NULL) return false;
    if (subsurface->synchronized) return true;
    surface = subsurface->parent;
  }
  return false;
}

static void
zn_paced_surface_hold(struct zn_paced_surface *self)
{
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  int64_t left =
      self->not_before_nsec - ((int64_t)now.tv_sec * NSEC_PER_SEC + now.tv_nsec);
  struct zn_held_commit *held;
  if (self->not_before_nsec > 0 && left > 0 &&
      (held = zn_held_commit_create(self->surface))) {
    int64_t msec = (left + NSEC_PER_MSEC - 1) / NSEC_PER_MSEC;
    held->source = wl_event_loop_add_timer(
        get_loop(self->surface), zn_held_commit_release, held);
    wl_event_source_timer_update(held->source, msec < INT_MAX ? msec : INT_MAX);
  }

  struct zn_fifo_commit *commit, *other;
  if ((self->sets_barrier || self->waits) &&
      (commit = zalloc(sizeof *commit))) {
    bool barrier = self->barrier;
    wl_list_for_each (other, &self->commit_list, link)
      barrier |= other->sets_barrier;
    commit->seq = self->surface->pending.seq;
    commit->sets_barrier = self->sets_barrier;
    commit->waits = self->waits && barrier && !is_synchronized(self->surface);
    if (commit->waits) wlr_surface_lock_pending(self->surface);
    wl_list_insert(self->commit_list.prev, &commit->link);
  }

  self->not_before_nsec = 0;
  self->sets_barrier = self->waits = false;
}

/** wlroots has no event for a commit that is about to be made: this is one. */
static void
zn_commit_gate_handle_request(void *data, enum wl_protocol_logger_type type,
    const struct wl_protocol_logger_message *request)
{
  UNUSED(data);
  if (type != WL_PROTOCOL_LOGGER_REQUEST ||
      request->message != &wl_surface_interface.methods[SURFACE_COMMIT])
    return;

  struct wlr_surface *surface = wlr_surface_from_resource(request->resource);
  struct zn_paced_surface *paced = zn_paced_surface_find(surface);
  if (paced) zn_paced_surface_hold(paced);

  struct wlr_dmabuf_attributes picture;
  struct zn_held_commit *held;
  if ((surface->pending.committed & WLR_SURFACE_STATE_BUFFER) &&
      surface->pending.buffer &&
      wlr_buffer_get_dmabuf(surface->pending.buffer, &picture) &&
      zn_find_unfinished(&picture) >= 0 &&
      (held = zn_held_commit_create(surface))) {
    held->picture = picture;
    zn_held_commit_handle_drawn(-1, 0, held);
  }
}

/* --- one picture after the other ------------------------------------------- */

static void
zn_paced_surface_handle_commit(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_paced_surface *self =
      zn_container_of(listener, self, commit_listener);
  struct zn_fifo_commit *commit, *tmp;
  wl_list_for_each_safe (commit, tmp, &self->commit_list, link) {
    if ((int32_t)(self->surface->current.seq - commit->seq) < 0) break;
    if (commit->sets_barrier) {
      self->barrier = true;
      self->barrier_msec = zn_server_now_msec();
      wl_event_source_timer_update(self->hidden_timer, HIDDEN_MSEC);
    }
    wl_list_remove(&commit->link);
    free(commit);
  }
}

/** The barrier is gone: applies what waited for that, up to the next one. */
static void
zn_paced_surface_go_on(struct zn_paced_surface *self)
{
  struct zn_fifo_commit *commit, *next;
  self->barrier = false;
  do {
    next = NULL;
    wl_list_for_each (commit, &self->commit_list, link) {
      if (commit->waits) next = commit;
      if (commit->waits || commit->sets_barrier) break;
    }
    if (next) {
      next->waits = false;
      wlr_surface_unlock_cached(self->surface, next->seq);
    }
  } while (next && !self->barrier);
}

static int
zn_paced_surface_handle_hidden_timer(void *data)
{
  zn_paced_surface_go_on(data);
  return 0;
}

void
zn_commit_gate_note_shown(struct wlr_surface *surface)
{
  struct zn_paced_surface *self = zn_paced_surface_find(surface);
  if (self && zn_server_now_msec() - self->barrier_msec >= HALF_A_FRAME_MSEC)
    self->shown = true;
}

void
zn_commit_gate_go_on(void)
{
  struct zn_paced_surface *self;
  wl_list_for_each (self, &paced_surface_list, link) {
    if (self->shown) zn_paced_surface_go_on(self);
    self->shown = false;
  }
}

static void
zn_paced_surface_handle_destroy(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_paced_surface *self =
      zn_container_of(listener, self, destroy_listener);
  if (self->fifo) wl_resource_set_user_data(self->fifo, NULL);
  if (self->timer) wl_resource_set_user_data(self->timer, NULL);
  struct zn_fifo_commit *commit, *tmp;
  wl_list_for_each_safe (commit, tmp, &self->commit_list, link) free(commit);
  wl_event_source_remove(self->hidden_timer);
  wl_list_remove(&self->commit_listener.link);
  wl_list_remove(&self->destroy_listener.link);
  wl_list_remove(&self->link);
  free(self);
}

static struct zn_paced_surface *
zn_paced_surface_get(struct wlr_surface *surface)
{
  struct zn_paced_surface *self = zn_paced_surface_find(surface);
  if (self) return self;
  self = zalloc(sizeof *self);
  if (self == NULL) return NULL;
  self->surface = surface;
  wl_list_init(&self->commit_list);
  self->hidden_timer = wl_event_loop_add_timer(
      get_loop(surface), zn_paced_surface_handle_hidden_timer, self);
  self->commit_listener.notify = zn_paced_surface_handle_commit;
  wl_signal_add(&surface->events.commit, &self->commit_listener);
  self->destroy_listener.notify = zn_paced_surface_handle_destroy;
  wl_signal_add(&surface->events.destroy, &self->destroy_listener);
  wl_list_insert(&paced_surface_list, &self->link);
  return self;
}

/* --- wp_fifo_v1 ------------------------------------------------------------ */

static void
handle_fifo_resource_destroy(struct wl_resource *resource)
{
  struct zn_paced_surface *self = wl_resource_get_user_data(resource);
  if (self) self->fifo = NULL;
}

/** @return NULL if the surface is gone; the app is told */
static struct zn_paced_surface *
zn_paced_surface_from_fifo(struct wl_resource *resource)
{
  struct zn_paced_surface *self = wl_resource_get_user_data(resource);
  if (self == NULL)
    wl_resource_post_error(
        resource, WP_FIFO_V1_ERROR_SURFACE_DESTROYED, "the surface is gone");
  return self;
}

static void
handle_set_barrier(struct wl_client *client, struct wl_resource *resource)
{
  UNUSED(client);
  struct zn_paced_surface *self = zn_paced_surface_from_fifo(resource);
  if (self) self->sets_barrier = true;
}

static void
handle_wait_barrier(struct wl_client *client, struct wl_resource *resource)
{
  UNUSED(client);
  struct zn_paced_surface *self = zn_paced_surface_from_fifo(resource);
  if (self) self->waits = true;
}

static const struct wp_fifo_v1_interface fifo_interface = {
    .set_barrier = handle_set_barrier,
    .wait_barrier = handle_wait_barrier,
    .destroy = zn_protocol_handle_destroy,
};

static void
handle_get_fifo(struct wl_client *client, struct wl_resource *manager,
    uint32_t id, struct wl_resource *surface)
{
  struct zn_paced_surface *self =
      zn_paced_surface_get(wlr_surface_from_resource(surface));
  if (self == NULL) {
    wl_client_post_no_memory(client);
    return;
  }
  if (self->fifo) {
    wl_resource_post_error(manager, WP_FIFO_MANAGER_V1_ERROR_ALREADY_EXISTS,
        "the surface has a wp_fifo_v1 already");
    return;
  }
  self->fifo = zn_protocol_create_resource(client, &wp_fifo_v1_interface,
      wl_resource_get_version(manager), id, &fifo_interface, self,
      handle_fifo_resource_destroy);
}

static const struct wp_fifo_manager_v1_interface fifo_manager_interface = {
    .destroy = zn_protocol_handle_destroy,
    .get_fifo = handle_get_fifo,
};

/* --- wp_commit_timing_v1 --------------------------------------------------- */

static void
handle_timer_resource_destroy(struct wl_resource *resource)
{
  struct zn_paced_surface *self = wl_resource_get_user_data(resource);
  if (self) self->timer = NULL;
}

static void
handle_set_timestamp(struct wl_client *client, struct wl_resource *resource,
    uint32_t sec_high, uint32_t sec_low, uint32_t nsec)
{
  UNUSED(client);
  struct zn_paced_surface *self = wl_resource_get_user_data(resource);
  if (self == NULL) {
    wl_resource_post_error(resource,
        WP_COMMIT_TIMER_V1_ERROR_SURFACE_DESTROYED, "the surface is gone");
  } else if (nsec >= NSEC_PER_SEC) {
    wl_resource_post_error(resource,
        WP_COMMIT_TIMER_V1_ERROR_INVALID_TIMESTAMP, "too many nanoseconds");
  } else if (self->not_before_nsec > 0) {
    wl_resource_post_error(resource, WP_COMMIT_TIMER_V1_ERROR_TIMESTAMP_EXISTS,
        "the next commit has a time already");
  } else {
    // later than anyone lives is as good as that
    int64_t sec = (int64_t)((uint64_t)sec_high << 32 | sec_low);
    if (sec < 0 || sec > UINT32_MAX) sec = UINT32_MAX;
    self->not_before_nsec = sec * NSEC_PER_SEC + nsec;
  }
}

static const struct wp_commit_timer_v1_interface timer_interface = {
    .set_timestamp = handle_set_timestamp,
    .destroy = zn_protocol_handle_destroy,
};

static void
handle_get_timer(struct wl_client *client, struct wl_resource *manager,
    uint32_t id, struct wl_resource *surface)
{
  struct zn_paced_surface *self =
      zn_paced_surface_get(wlr_surface_from_resource(surface));
  if (self == NULL) {
    wl_client_post_no_memory(client);
    return;
  }
  if (self->timer) {
    wl_resource_post_error(manager,
        WP_COMMIT_TIMING_MANAGER_V1_ERROR_COMMIT_TIMER_EXISTS,
        "the surface has a wp_commit_timer_v1 already");
    return;
  }
  self->timer = zn_protocol_create_resource(client,
      &wp_commit_timer_v1_interface, wl_resource_get_version(manager), id,
      &timer_interface, self, handle_timer_resource_destroy);
}

static const struct wp_commit_timing_manager_v1_interface
    timing_manager_interface = {
        .destroy = zn_protocol_handle_destroy,
        .get_timer = handle_get_timer,
};

void
zn_commit_gate_init(struct wl_display *display)
{
  wl_list_init(&paced_surface_list);
  wl_display_add_protocol_logger(display, zn_commit_gate_handle_request, NULL);
  zn_protocol_add_global(
      display, &wp_fifo_manager_v1_interface, 1, &fifo_manager_interface);
  zn_protocol_add_global(display, &wp_commit_timing_manager_v1_interface, 1,
      &timing_manager_interface);
}
