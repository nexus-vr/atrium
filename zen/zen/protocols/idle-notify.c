#include <ext-idle-notify-v1-protocol.h>
#include <zen-common.h>

#include "picture.h"
#include "zen/server.h"

/** ext_idle_notify_v1: tells apps (a chat, say) when the user has done nothing
 * for so long, and when they are back. */
struct zn_idle_notification {
  struct wl_resource *resource;
  struct wl_list link;  // notification_list
  struct wl_event_source *timer;
  int64_t start_msec;  // counts from here, or from the last thing the user did
  uint32_t timeout_msec;
  bool input_only;  // also while something asks to stay awake
  bool idle;
};

#define CHECK_MSEC 1000              // while something asks to stay awake
#define LONGEST_TIMER_MSEC 3600000  // it is set again after that

static struct wl_list notification_list;

static int
zn_idle_notification_handle_timer(void *data)
{
  struct zn_idle_notification *self = data;
  struct zn_server *server = zn_server_get_singleton();
  int64_t last = server->last_activity_msec > self->start_msec
                     ? server->last_activity_msec
                     : self->start_msec;
  int64_t left = last + self->timeout_msec - zn_server_now_msec();
  if (left <= 0 && !self->input_only && zn_server_idle_inhibited())
    left = CHECK_MSEC;

  if (left > 0) {
    wl_event_source_timer_update(self->timer,
        left < LONGEST_TIMER_MSEC ? left : LONGEST_TIMER_MSEC);
  } else {
    self->idle = true;
    ext_idle_notification_v1_send_idled(self->resource);
  }
  return 0;
}

void
zn_idle_notify_activity(void)
{
  struct zn_idle_notification *self;
  if (notification_list.next == NULL) return;  // Zen is still starting
  wl_list_for_each (self, &notification_list, link) {
    if (!self->idle) continue;
    self->idle = false;
    ext_idle_notification_v1_send_resumed(self->resource);
    zn_idle_notification_handle_timer(self);
  }
}

static void
handle_notification_resource_destroy(struct wl_resource *resource)
{
  struct zn_idle_notification *self = wl_resource_get_user_data(resource);
  wl_event_source_remove(self->timer);
  wl_list_remove(&self->link);
  free(self);
}

static const struct ext_idle_notification_v1_interface notification_interface =
    {
        .destroy = zn_protocol_handle_destroy,
};

static void
zn_idle_notification_create(struct wl_client *client,
    struct wl_resource *notifier, uint32_t id, uint32_t timeout_msec,
    bool input_only)
{
  struct zn_idle_notification *self = zalloc(sizeof *self);
  if (self == NULL) {
    wl_client_post_no_memory(client);
    return;
  }
  self->timer = wl_event_loop_add_timer(zn_server_get_singleton()->loop,
      zn_idle_notification_handle_timer, self);
  self->resource = zn_protocol_create_resource(client,
      &ext_idle_notification_v1_interface, wl_resource_get_version(notifier),
      id, &notification_interface, self, handle_notification_resource_destroy);
  if (self->resource == NULL) {
    wl_event_source_remove(self->timer);
    free(self);
    return;
  }
  wl_list_insert(&notification_list, &self->link);
  self->start_msec = zn_server_now_msec();
  self->timeout_msec = timeout_msec;
  self->input_only = input_only;
  zn_idle_notification_handle_timer(self);
}

static void
handle_get_idle_notification(struct wl_client *client,
    struct wl_resource *notifier, uint32_t id, uint32_t timeout_msec,
    struct wl_resource *seat)
{
  UNUSED(seat);  // there is one
  zn_idle_notification_create(client, notifier, id, timeout_msec, false);
}

static void
handle_get_input_idle_notification(struct wl_client *client,
    struct wl_resource *notifier, uint32_t id, uint32_t timeout_msec,
    struct wl_resource *seat)
{
  UNUSED(seat);
  zn_idle_notification_create(client, notifier, id, timeout_msec, true);
}

static const struct ext_idle_notifier_v1_interface interface = {
    .destroy = zn_protocol_handle_destroy,
    .get_idle_notification = handle_get_idle_notification,
    .get_input_idle_notification = handle_get_input_idle_notification,
};

void
zn_idle_notify_init(struct wl_display *display)
{
  wl_list_init(&notification_list);
  zn_protocol_add_global(
      display, &ext_idle_notifier_v1_interface, 2, &interface);
}
