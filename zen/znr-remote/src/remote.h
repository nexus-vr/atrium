#pragma once

#include <wayland-server-core.h>
#include <zen-remote/server/peer-manager.h>
#include <zen-remote/server/session.h>

#include <memory>
#include <mutex>

#include "session.h"
#include "znr-remote.h"

class LateLoop;

/** A session that is being made, in a thread of its own. */
struct znr_attempt {
  ~znr_attempt();

  std::shared_ptr<zen::remote::server::ISession> session;
  LateLoop *loop;  // the session's

  std::mutex mutex;
  enum { kUnderWay, kFailed, kConnected } state = kUnderWay;
  bool wanted = true;  // it is still to be told how it went
};

struct znr_remote_impl {
  znr_remote base;

  wl_display *display;

  std::shared_ptr<zen::remote::server::IPeerManager> peer_manager;
  wl_list peer_list;  // znr_peer_impl::link

  std::shared_ptr<znr_attempt> attempt;  // null, under way or failed
  int answer_fd;                         // readable: it is over
  wl_event_source *answer_source;
};
