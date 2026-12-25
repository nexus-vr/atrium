#include "session.h"

#include <zen-common.h>

#include "loop.h"

static void
znr_session_handle_disconnect(znr_session_impl *self)
{
  wl_signal_emit(&self->base.events.disconnected, NULL);
}

static void
znr_xr_pose_copy(struct znr_xr_pose *dst, const zen::remote::XrPose &src)
{
  for (int i = 0; i < 3; i++) dst->position[i] = src.position[i];
  for (int i = 0; i < 4; i++) dst->orientation[i] = src.orientation[i];
}

static void
znr_session_handle_xr_input(
    znr_session_impl *self, const zen::remote::XrInputState &state)
{
  struct znr_xr_input_state event = {};
  event.sequence = state.sequence;
  for (int i = 0; i < 2; i++) {
    const auto &src = state.hands[i];
    auto *dst = &event.hands[i];
    dst->active = src.active;
    dst->source = static_cast<enum znr_xr_pointer_source>(src.source);
    znr_xr_pose_copy(&dst->aim, src.aim);
    dst->select = src.select;
    dst->squeeze = src.squeeze;
    dst->thumbstick[0] = src.thumbstick[0];
    dst->thumbstick[1] = src.thumbstick[1];
    dst->buttons = src.buttons;
  }
  event.head_valid = state.head_valid;
  znr_xr_pose_copy(&event.head, state.head);

  wl_signal_emit(&self->base.events.xr_input, &event);
}

znr_session_impl *
znr_session_create(std::shared_ptr<zen::remote::server::ISession> proxy,
    struct wl_event_loop *loop)
{
  auto self = new znr_session_impl();
  if (self == nullptr) {
    zn_error("Failed to allocate memory");
    goto err;
  }

  self->proxy = std::move(proxy);
  wl_signal_init(&self->base.events.disconnected);
  wl_signal_init(&self->base.events.xr_input);
  self->disconnect_signal_connection = self->proxy->on_disconnect.Connect(
      std::bind(znr_session_handle_disconnect, self));

  // Controller / hand input is optional: older headset apps simply never
  // answer, and the desktop keeps working with mouse input only.
  self->xr_input_poller = zen::remote::server::CreateXrInputPoller(
      self->proxy, std::unique_ptr<zen::remote::ILoop>(new Loop(loop)));
  if (self->xr_input_poller) {
    self->xr_input_signal_connection = self->xr_input_poller->on_input.Connect(
        [self](const zen::remote::XrInputState &state) {
          znr_session_handle_xr_input(self, state);
        });
  } else {
    zn_warn("Failed to start XR input polling; controllers are disabled");
  }

  return self;

err:
  return nullptr;
}

void
znr_session_destroy(znr_session *parent)
{
  struct znr_session_impl *self = zn_container_of(parent, self, base);

  if (self->xr_input_signal_connection) {
    self->xr_input_signal_connection->Disconnect();
  }
  self->xr_input_poller.reset();

  self->disconnect_signal_connection->Disconnect();

  wl_list_remove(&self->base.events.disconnected.listener_list);
  wl_list_remove(&self->base.events.xr_input.listener_list);
  delete self;
}
