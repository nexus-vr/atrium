#include "zen/frame-export.h"

#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <zen-common.h>

#include "zen/board.h"
#include "zen/compose.h"
#include "zen/cursor.h"
#include "zen/server.h"
#include "zen/view.h"
#include "zen/wlr/render/glew.h"

#define INTERVAL_MSEC 33

struct zn_frame_client {
  int fd;
  struct wl_event_source *source;
  struct wl_event_source *timer;

  struct zn_view *view;  // nullable: before it has named one
  struct wl_listener view_destroy_listener;

  bool reading;  // it has a picture and isn't done with it
  int64_t last_msec;

  uint8_t *pixels;  // shared with it; nullable
  int32_t width, height;
  uint32_t serial;  // of the picture it has
  bool pointed;
  int32_t pointer_x, pointer_y;

  bool with_menus;  // it wants them in the picture, for a remote desktop
  uint32_t menus_serial;
};

static void
zn_frame_client_forget_pixels(struct zn_frame_client *self)
{
  if (self->pixels) munmap(self->pixels, (size_t)4 * self->width * self->height);
  self->pixels = NULL;
}

static void
zn_frame_client_destroy(struct zn_frame_client *self)
{
  if (self->view) {
    wl_list_remove(&self->view_destroy_listener.link);
    self->view->viewers--;
    if (self->with_menus) self->view->menu_viewers--;
  }
  zn_frame_client_forget_pixels(self);
  wl_event_source_remove(self->timer);
  wl_event_source_remove(self->source);
  close(self->fd);
  free(self);
}

static void
zn_frame_client_close(struct zn_frame_client *self)
{
  static const char message[] = "{\"closed\":true}";
  (void)!send(
      self->fd, message, sizeof message - 1, MSG_DONTWAIT | MSG_NOSIGNAL);
  zn_frame_client_destroy(self);
}

static void
zn_frame_client_handle_view_destroy(struct wl_listener *listener, void *data)
{
  UNUSED(data);
  struct zn_frame_client *self =
      zn_container_of(listener, self, view_destroy_listener);
  zn_frame_client_close(self);
}

/** Shares memory for a picture of this size. @return the file, or -1 */
static int
zn_frame_client_make_pixels(
    struct zn_frame_client *self, int32_t width, int32_t height)
{
  size_t size = (size_t)4 * width * height;
  zn_frame_client_forget_pixels(self);
  int file = memfd_create("zen-frames", MFD_CLOEXEC | MFD_ALLOW_SEALING);
  if (file < 0) return -1;
  // sealed: the other side can't cut it short while Zen writes to it
  if (ftruncate(file, size) != 0 ||
      fcntl(file, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL) < 0) {
    close(file);
    return -1;
  }
  void *pixels = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, file, 0);
  if (pixels == MAP_FAILED) {
    close(file);
    return -1;
  }
  self->pixels = pixels;
  self->width = width;
  self->height = height;
  return file;
}

/** @param file goes with the text, unless it is -1 */
static bool
zn_frame_client_send(struct zn_frame_client *self, char *text, int file)
{
  struct iovec data = {.iov_base = text, .iov_len = strlen(text)};
  struct msghdr message = {.msg_iov = &data, .msg_iovlen = 1};
  union {
    struct cmsghdr header;
    char space[CMSG_SPACE(sizeof(int))];
  } control = {0};
  if (file >= 0) {
    message.msg_control = &control;
    message.msg_controllen = sizeof control;
    struct cmsghdr *header = CMSG_FIRSTHDR(&message);
    header->cmsg_level = SOL_SOCKET;
    header->cmsg_type = SCM_RIGHTS;
    header->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(header), &file, sizeof file);
  }
  return sendmsg(self->fd, &message, MSG_DONTWAIT | MSG_NOSIGNAL) ==
         (ssize_t)data.iov_len;
}

/** Where the user points on the window, in surface pixels. */
static bool
zn_frame_client_get_pointer(struct zn_frame_client *self, double *x, double *y)
{
  struct zn_cursor *cursor = zn_server_get_singleton()->scene->cursor;
  struct zn_view *view = NULL;
  if (cursor->board == NULL || cursor->board != self->view->board) return false;
  zn_board_get_surface_at(
      cursor->board, cursor->x, cursor->y, NULL, NULL, &view);
  if (view != self->view) return false;

  struct wlr_fbox fbox;
  zn_view_get_surface_fbox(view, &fbox);
  *x = cursor->x - fbox.x;
  *y = cursor->y - fbox.y;
  return true;
}

struct zn_frame_menus {
  struct zn_frame_client *client;
  const struct wlr_box *geometry;  // of the window, in surface pixels
  bool draw;                       // or only look whether they are the same
  uint32_t serial;
};

/** One surface of an open menu: over the window, as far as it is inside. */
static void
zn_frame_menus_handle_surface(
    struct wlr_surface *surface, int sx, int sy, void *data)
{
  struct zn_frame_menus *self = data;
  struct zn_frame_client *client = self->client;
  // another number when one comes, goes, moves or changes
  self->serial = self->serial * 31 + surface->current.seq;
  self->serial = self->serial * 31 + ((uint32_t)sx << 16 ^ (uint32_t)sy) + 1;
  struct wlr_texture *texture = wlr_surface_get_texture(surface);
  if (!self->draw || texture == NULL || !wlr_texture_is_glew(texture)) return;

  float scale_x = (float)client->width / self->geometry->width;
  float scale_y = (float)client->height / self->geometry->height;
  struct wlr_box box = {
      .x = lroundf((sx - self->geometry->x) * scale_x),
      .y = lroundf((sy - self->geometry->y) * scale_y),
      .width = lroundf(surface->current.width * scale_x),
      .height = lroundf(surface->current.height * scale_y),
  };
  struct wlr_box whole = {.width = client->width, .height = client->height};
  struct wlr_box inside;
  if (!wlr_box_intersection(&inside, &box, &whole)) return;

  int32_t width = texture->width, height = texture->height;
  uint8_t *pixels = malloc((size_t)4 * width * height);
  if (pixels &&
      wlr_glew_texture_read(texture, 0, 0, width, height, pixels)) {
    for (int32_t y = inside.y; y < inside.y + inside.height; y++) {
      uint8_t *to = client->pixels + 4 * ((size_t)y * client->width + inside.x);
      uint8_t *row = pixels + (size_t)4 * width *
                                  ((int64_t)(y - box.y) * height / box.height);
      for (int32_t x = inside.x; x < inside.x + inside.width; x++, to += 4) {
        uint8_t *from = row + 4 * ((int64_t)(x - box.x) * width / box.width);
        for (int i = 0; i < 4; i++)  // premultiplied
          to[i] = from[i] + to[i] * (255 - from[3]) / 255;
      }
    }
  }
  free(pixels);
}

static uint32_t
zn_frame_client_do_menus(
    struct zn_frame_client *self, const struct wlr_box *geometry, bool draw)
{
  struct zn_frame_menus menus = {self, geometry, draw, 0};
  if (self->with_menus)
    self->view->impl->for_each_popup_surface(
        self->view, zn_frame_menus_handle_surface, &menus);
  return menus.serial;
}

/** Sends what is new. @return false if the client is lost */
static bool
zn_frame_client_update(struct zn_frame_client *self)
{
  struct zn_picture *picture = self->view->picture;
  struct wlr_box geometry, box;
  uint32_t serial = picture->serial;
  if (!zn_view_get_content(self->view, &geometry, &box)) return true;

  double x, y;
  int32_t pointer_x = 0, pointer_y = 0;
  bool pointed = zn_frame_client_get_pointer(self, &x, &y);
  if (pointed) {
    pointer_x = lround((x - geometry.x) * box.width / geometry.width);
    pointer_y = lround((y - geometry.y) * box.height / geometry.height);
    // on a menu that reaches further than the window
    pointed = pointer_x >= 0 && pointer_x < box.width && pointer_y >= 0 &&
              pointer_y < box.height;
  }

  bool resized = self->pixels == NULL || self->width != box.width ||
                 self->height != box.height;
  uint32_t menus_serial = zn_frame_client_do_menus(self, &geometry, false);
  bool changed = resized || self->serial != serial ||
                 self->menus_serial != menus_serial;
  if (!changed && self->pointed == pointed && self->pointer_x == pointer_x &&
      self->pointer_y == pointer_y)
    return true;

  int file = -1;
  if (resized) {
    file = zn_frame_client_make_pixels(self, box.width, box.height);
    if (file < 0) return false;
  }
  if (changed && !wlr_glew_texture_read(picture->texture, box.x, box.y,
                     box.width, box.height, self->pixels)) {
    if (file >= 0) close(file);
    return false;
  }
  if (changed) zn_frame_client_do_menus(self, &geometry, true);

  char pointer[32] = "null", text[128];
  if (pointed)
    snprintf(pointer, sizeof pointer, "[%d,%d]", pointer_x, pointer_y);
  snprintf(text, sizeof text,
      "{\"width\":%d,\"height\":%d,\"changed\":%s,\"pointer\":%s}",
      box.width, box.height, changed ? "true" : "false", pointer);
  bool sent = zn_frame_client_send(self, text, file);
  if (file >= 0) close(file);

  self->serial = serial;
  self->menus_serial = menus_serial;
  self->pointed = pointed;
  self->pointer_x = pointer_x;
  self->pointer_y = pointer_y;
  self->reading = true;
  self->last_msec = zn_server_now_msec();
  return sent;
}

static int
zn_frame_client_handle_timer(void *data)
{
  struct zn_frame_client *self = data;
  if (!zn_server_get_singleton()->screen_locked &&
      !zn_frame_client_update(self)) {
    zn_frame_client_destroy(self);
    return 0;
  }
  if (!self->reading) wl_event_source_timer_update(self->timer, INTERVAL_MSEC);
  return 0;
}

static int
zn_frame_client_handle_message(int fd, uint32_t mask, void *data)
{
  UNUSED(mask);
  struct zn_frame_client *self = data;
  char text[64] = "";
  if (recv(fd, text, sizeof text - 1, MSG_DONTWAIT) <= 0) {  // it is gone
    zn_frame_client_destroy(self);
    return 0;
  }

  unsigned long id;
  if (self->view == NULL) {
    if (sscanf(text, "window %lu", &id) == 1)
      self->view = zn_frame_export_find_view(id);
    self->with_menus = strstr(text, " menus") != NULL;
    if (self->view == NULL) {
      zn_frame_client_close(self);
      return 0;
    }
    wl_signal_add(&self->view->events.destroy, &self->view_destroy_listener);
    self->view->viewers++;
    if (self->with_menus) self->view->menu_viewers++;
    wl_event_source_timer_update(self->timer, 1);
  } else if (self->reading) {
    self->reading = false;
    int64_t left = self->last_msec + INTERVAL_MSEC - zn_server_now_msec();
    wl_event_source_timer_update(self->timer, left > 1 ? left : 1);
  }
  return 0;
}

static int
zn_frame_export_handle_connection(int fd, uint32_t mask, void *data)
{
  UNUSED(mask);
  struct zn_server *server = data;
  int client = accept4(fd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
  if (client < 0) return 0;

  struct zn_frame_client *self = zalloc(sizeof *self);
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    close(client);
    return 0;
  }
  self->fd = client;
  self->view_destroy_listener.notify = zn_frame_client_handle_view_destroy;
  self->source = wl_event_loop_add_fd(server->loop, client, WL_EVENT_READABLE,
      zn_frame_client_handle_message, self);
  self->timer = wl_event_loop_add_timer(
      server->loop, zn_frame_client_handle_timer, self);
  return 0;
}

void
zn_frame_export_init(struct zn_server *server)
{
  struct sockaddr_un address = {.sun_family = AF_UNIX};
  const char *runtime = getenv("XDG_RUNTIME_DIR");
  snprintf(address.sun_path, sizeof address.sun_path, "%s/zen-frames",
      runtime ? runtime : "/tmp");

  int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  unlink(address.sun_path);  // left by one that crashed
  mode_t mask = umask(0077);
  bool bound = bind(fd, (struct sockaddr *)&address, sizeof address) == 0;
  umask(mask);
  if (!bound || listen(fd, 8) != 0) {
    zn_warn("No %s: windows can't be shared or recorded", address.sun_path);
    if (fd >= 0) close(fd);
    return;
  }
  wl_event_loop_add_fd(server->loop, fd, WL_EVENT_READABLE,
      zn_frame_export_handle_connection, server);
}
