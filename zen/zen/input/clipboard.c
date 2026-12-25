#include "zen/input/clipboard.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/xwayland.h>
#include <xcb/xfixes.h>

#include "zen-common.h"
#include "zen/input/input-manager.h"
#include "zen/input/seat.h"
#include "zen/server.h"

#define LIMIT (10 * 1024 * 1024)  // bytes, of all that is kept
#define PIECE 65536               // ... read at once: all a pipe holds
#define SECRET "x-kde-passwordManagerHint"

/** One of each kind is kept: the first the app has. Text answers to all of
 * its names later. */
enum { TEXT, PICTURE, FILES, CUT_OR_COPIED_FILES, KINDS };
static const char *const kinds[KINDS][5] = {
    [TEXT] = {"text/plain;charset=utf-8", "UTF8_STRING", "text/plain", "TEXT"},
    [PICTURE] = {"image/png", "image/jpeg", "image/webp", "image/bmp"},
    [FILES] = {"text/uri-list"},
    [CUT_OR_COPIED_FILES] = {"x-special/gnome-copied-files"},
};

struct zn_clip {
  struct zn_clipboard *clipboard;
  const char *type;  // null: nothing of this kind
  struct wl_array data;
  struct wl_event_source *reading;  // null: all of it is there
  int fd;
};

struct zn_clipboard {
  struct wlr_seat *seat;
  struct wl_display *display;
  struct zn_clip clips[KINDS];
  struct wlr_data_source *offered;  // ours, while the selection is
  struct wl_event_source *offer_source;  // null: no app has just closed
  struct wl_listener set_selection_listener;
};

/** Hands a clip to an app that pastes it, as fast as that reads. */
struct zn_clip_transfer {
  struct wl_event_source *source;
  int fd;
  size_t size, sent;
  char data[];
};

static int
zn_clip_transfer_handle_writable(int fd, uint32_t mask, void *data)
{
  struct zn_clip_transfer *self = data;
  ssize_t n = mask & (WL_EVENT_HANGUP | WL_EVENT_ERROR)
                  ? 0
                  : write(fd, self->data + self->sent, self->size - self->sent);
  if (n < 0 && (errno == EAGAIN || errno == EINTR)) return 0;
  if (n > 0) self->sent += n;
  if (n > 0 && self->sent < self->size) return 0;
  wl_event_source_remove(self->source);
  close(self->fd);
  free(self);
  return 0;
}

struct zn_clipboard_source {
  struct wlr_data_source base;
  struct zn_clipboard *clipboard;
};

static void
zn_clipboard_source_send(
    struct wlr_data_source *base, const char *mime_type, int32_t fd)
{
  struct zn_clipboard_source *self = zn_container_of(base, self, base);
  struct zn_clipboard *clipboard = self->clipboard;
  struct zn_clip *clip = NULL;
  for (int kind = 0; clipboard && kind < KINDS; kind++) {
    for (int i = 0; clipboard->clips[kind].type && kinds[kind][i]; i++)
      if (strcmp(kinds[kind][i], mime_type) == 0) clip = &clipboard->clips[kind];
  }

  struct zn_clip_transfer *transfer =
      clip ? malloc(sizeof *transfer + clip->data.size) : NULL;
  if (transfer == NULL) {
    close(fd);
    return;
  }
  *transfer = (struct zn_clip_transfer){.fd = fd, .size = clip->data.size};
  memcpy(transfer->data, clip->data.data, clip->data.size);
  fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
  transfer->source =
      wl_event_loop_add_fd(wl_display_get_event_loop(clipboard->display), fd,
          WL_EVENT_WRITABLE, zn_clip_transfer_handle_writable, transfer);
}

static void
zn_clipboard_source_destroy(struct wlr_data_source *base)
{
  struct zn_clipboard_source *self = zn_container_of(base, self, base);
  if (self->clipboard) self->clipboard->offered = NULL;
  free(self);
}

static const struct wlr_data_source_impl zn_clipboard_source_impl = {
    .send = zn_clipboard_source_send,
    .destroy = zn_clipboard_source_destroy,
};

static void
zn_clip_stop_reading(struct zn_clip *self)
{
  if (self->reading == NULL) return;
  wl_event_source_remove(self->reading);
  close(self->fd);
  self->reading = NULL;
}

static void
zn_clip_clear(struct zn_clip *self)
{
  zn_clip_stop_reading(self);
  wl_array_release(&self->data);
  wl_array_init(&self->data);
  self->type = NULL;
}

/** The app is gone and all it had is here: now it is ours to give. */
static void
zn_clipboard_offer(void *data)
{
  struct zn_clipboard *self = data;
  self->offer_source = NULL;
  if (self->seat->selection_source) return;

  struct zn_clipboard_source *source = zalloc(sizeof *source);
  if (source == NULL) return;
  wlr_data_source_init(&source->base, &zn_clipboard_source_impl);
  source->clipboard = self;
  for (int kind = 0; kind < KINDS; kind++) {
    struct zn_clip *clip = &self->clips[kind];
    if (clip->type && clip->reading) {  // it will be asked again then
      wlr_data_source_destroy(&source->base);
      return;
    }
    for (int i = 0; clip->type && kinds[kind][i]; i++) {
      if (kind != TEXT && strcmp(kinds[kind][i], clip->type) != 0) continue;
      char **type = wl_array_add(&source->base.mime_types, sizeof *type);
      if (type) *type = strdup(kinds[kind][i]);
    }
  }
  if (source->base.mime_types.size == 0) {
    wlr_data_source_destroy(&source->base);
    return;
  }
  self->offered = &source->base;
  wlr_seat_set_selection(self->seat, self->offered,
      wl_display_next_serial(self->display));
}

static void
zn_clipboard_schedule_offer(struct zn_clipboard *self)
{
  if (self->offer_source) return;
  self->offer_source = wl_event_loop_add_idle(
      wl_display_get_event_loop(self->display), zn_clipboard_offer, self);
}

static int
zn_clip_handle_readable(int fd, uint32_t mask, void *data)
{
  UNUSED(mask);
  struct zn_clip *self = data;
  struct zn_clipboard *clipboard = self->clipboard;
  size_t kept = PIECE;
  for (int kind = 0; kind < KINDS; kind++)
    kept += clipboard->clips[kind].data.size;
  char *room = kept <= LIMIT ? wl_array_add(&self->data, PIECE) : NULL;
  if (room == NULL) {
    zn_clip_clear(self);  // too large to keep
  } else {
    ssize_t n = read(fd, room, PIECE);
    self->data.size -= PIECE - (n > 0 ? n : 0);
    if (n > 0 || (n < 0 && (errno == EAGAIN || errno == EINTR))) return 0;
    zn_clip_stop_reading(self);
    if (self->data.size == 0) zn_clip_clear(self);
  }
  if (clipboard->seat->selection_source == NULL)
    zn_clipboard_schedule_offer(clipboard);
  return 0;
}

static void
zn_clip_read(
    struct zn_clip *self, struct wlr_data_source *source, const char *type)
{
  int fds[2];
  if (pipe2(fds, O_CLOEXEC | O_NONBLOCK) != 0) return;
  // the app may expect to write it all in one go
  fcntl(fds[1], F_SETFL, fcntl(fds[1], F_GETFL) & ~O_NONBLOCK);
  self->type = type;
  self->fd = fds[0];
  self->reading = wl_event_loop_add_fd(
      wl_display_get_event_loop(self->clipboard->display), self->fd,
      WL_EVENT_READABLE, zn_clip_handle_readable, self);
  wlr_data_source_send(source, type, fds[1]);
}

static bool
zn_clipboard_source_has(struct wlr_data_source *source, const char *type)
{
  char **each;
  wl_array_for_each (each, &source->mime_types) {
    if (strcmp(*each, type) == 0) return true;
  }
  return false;
}

/** Who else looks at them (the bell). */
static int (*next_x11_handler)(struct wlr_xwm *, xcb_generic_event_t *);

/** Sees X11's events before wlroots does. */
static int
zn_clipboard_handle_x11_event(struct wlr_xwm *xwm, xcb_generic_event_t *event)
{
  struct zn_clipboard *self =
      zn_server_get_singleton()->input_manager->seat->clipboard;

  // When an app closes wlroots asks for an empty clipboard, as if the app had
  // taken back what it copied. Only the event itself tells which it was.
  uint8_t subtype = ((xcb_xfixes_selection_notify_event_t *)event)->subtype;
  if ((event->response_type & 0x7f) >= 64 &&  // an extension's: XFixes or XKB
      (subtype == XCB_XFIXES_SELECTION_EVENT_SELECTION_WINDOW_DESTROY ||
          subtype == XCB_XFIXES_SELECTION_EVENT_SELECTION_CLIENT_CLOSE))
    zn_clipboard_schedule_offer(self);

  // Another part of something large? wlroots gives up if the pipe is full.
  for (int kind = 0; kind < KINDS; kind++) {
    struct zn_clip *clip = &self->clips[kind];
    if (clip->reading) zn_clip_handle_readable(clip->fd, 0, clip);
  }
  return next_x11_handler ? next_x11_handler(xwm, event) : 0;
}

static void
zn_clipboard_forget(struct zn_clipboard *self)
{
  for (int kind = 0; kind < KINDS; kind++) zn_clip_clear(&self->clips[kind]);
}

static void
zn_clipboard_handle_set_selection(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_clipboard *self =
      zn_container_of(listener, self, set_selection_listener);
  struct wlr_data_source *source = self->seat->selection_source;
  if (source == NULL) {
    zn_clipboard_schedule_offer(self);
    return;
  }
  if (source == self->offered) return;

  struct wlr_xwayland *xwayland = zn_server_get_singleton()->xwayland;
  if (xwayland &&
      xwayland->user_event_handler != zn_clipboard_handle_x11_event) {
    next_x11_handler = xwayland->user_event_handler;
    xwayland->user_event_handler = zn_clipboard_handle_x11_event;
  }
  zn_clipboard_forget(self);
  if (zn_clipboard_source_has(source, SECRET)) return;
  for (int kind = 0; kind < KINDS; kind++) {
    int i = 0;
    while (kinds[kind][i] && !zn_clipboard_source_has(source, kinds[kind][i]))
      i++;
    if (kinds[kind][i])
      zn_clip_read(&self->clips[kind], source, kinds[kind][i]);
  }
}

void
zn_clipboard_empty(struct zn_clipboard *self)
{
  if (self->offer_source == NULL) zn_clipboard_forget(self);
}

struct zn_clipboard *
zn_clipboard_create(struct wlr_seat *seat, struct wl_display *display)
{
  struct zn_clipboard *self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    return NULL;
  }
  self->seat = seat;
  self->display = display;
  for (int kind = 0; kind < KINDS; kind++) {
    self->clips[kind].clipboard = self;
    wl_array_init(&self->clips[kind].data);
  }
  self->set_selection_listener.notify = zn_clipboard_handle_set_selection;
  wl_signal_add(&seat->events.set_selection, &self->set_selection_listener);
  return self;
}

void
zn_clipboard_destroy(struct zn_clipboard *self)
{
  zn_clipboard_forget(self);
  if (self->offer_source) wl_event_source_remove(self->offer_source);
  if (self->offered) {
    struct zn_clipboard_source *source =
        zn_container_of(self->offered, source, base);
    source->clipboard = NULL;
  }
  wl_list_remove(&self->set_selection_listener.link);
  free(self);
}
