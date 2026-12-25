#pragma once

#include <zen-remote/loop.h>
#include <zen-remote/server/session.h>
#include <zen-remote/signal.h>
#include <zen-remote/xr-input.h>

#include <memory>

namespace zen::remote::server {

/**
 * Polls the connected headset for controller / hand input on a background
 * thread and emits `on_input` on the given loop whenever a new snapshot
 * arrives.
 */
struct IXrInputPoller {
  virtual ~IXrInputPoller() = default;

  Signal<void(const XrInputState &)> on_input;
};

/** `session` must already be connected. Returns nullptr on failure. */
std::unique_ptr<IXrInputPoller> CreateXrInputPoller(
    std::shared_ptr<ISession> &session, std::unique_ptr<ILoop> loop);

}  // namespace zen::remote::server
