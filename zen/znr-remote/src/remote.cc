#include "remote.h"

#include <sys/eventfd.h>
#include <unistd.h>
#include <zen-common.h>
#include <zen-remote/server/session.h>

#include <thread>
#include <vector>

#include "dispatcher.h"
#include "log.h"
#include "loop.h"
#include "peer.h"

/** Where a headset is. */
class Address final : public zen::remote::server::IPeer
{
 public:
  Address(const char *host, bool wired) : host_(host), wired_(wired) {};

  std::string host() override { return host_; }
  bool wired() override { return wired_; }
  uint64_t id() override { return 0; }

 private:
  std::string host_;
  bool wired_;
};

/** The event loop for a session that is made in another thread: what it wants
 * to be told about is added in the main thread, by Start. */
class LateLoop final : public zen::remote::ILoop
{
 public:
  LateLoop(wl_event_loop *wl_loop) : loop_(wl_loop) {};

  void AddFd(zen::remote::FdSource *source) override
  {
    if (started_)
      loop_.AddFd(source);
    else
      waiting_.push_back(source);
  }

  void RemoveFd(zen::remote::FdSource *source) override
  {
    if (started_) loop_.RemoveFd(source);
  }

  void Terminate() override { loop_.Terminate(); }

  void Start()
  {
    started_ = true;
    for (auto source : waiting_) loop_.AddFd(source);
    waiting_.clear();
  }

 private:
  Loop loop_;
  bool started_ = false;
  std::vector<zen::remote::FdSource *> waiting_;
};

struct znr_dispatcher *
znr_remote_create_dispatcher(
    struct znr_remote *parent, struct znr_session *session_base)
{
  znr_remote_impl *self = zn_container_of(parent, self, base);
  znr_session_impl *session = zn_container_of(session_base, session, base);

  auto dispatcher = znr_dispatcher_create(session->proxy, self->display);
  if (!dispatcher) {
    return nullptr;
  }

  return &dispatcher->base;
}

znr_attempt::~znr_attempt()
{
  // A session that failed must not be destroyed: it would close two files a
  // second time (zen-remote), by then somebody else's.
  if (state == kFailed) new auto(session);
}

void
znr_remote_connect(struct znr_remote *parent, const char *host, bool wired)
{
  znr_remote_impl *self = zn_container_of(parent, self, base);

  if (auto attempt = self->attempt) {
    std::lock_guard<std::mutex> lock(attempt->mutex);
    if (attempt->state != znr_attempt::kFailed) {
      attempt->wanted = false;
      self->attempt.reset();
    } else if (host) {
      attempt->state = znr_attempt::kUnderWay;  // the same one tries again
    }
  }
  if (host == nullptr) return;

  if (!self->attempt) {
    self->attempt = std::make_shared<znr_attempt>();
    self->attempt->loop =
        new LateLoop(wl_display_get_event_loop(self->display));
    self->attempt->session = zen::remote::server::CreateSession(
        std::unique_ptr<zen::remote::ILoop>(self->attempt->loop));
  }

  std::thread([attempt = self->attempt, answer_fd = self->answer_fd,
                  peer = std::make_shared<Address>(host, wired)] {
    bool connected = attempt->session->Connect(peer);

    std::lock_guard<std::mutex> lock(attempt->mutex);
    attempt->state =
        connected ? znr_attempt::kConnected : znr_attempt::kFailed;
    if (attempt->wanted) eventfd_write(answer_fd, 1);
  }).detach();
}

static int
znr_remote_handle_answer(int fd, uint32_t /*mask*/, void *data)
{
  auto self = static_cast<znr_remote_impl *>(data);
  eventfd_t count;
  eventfd_read(fd, &count);

  auto attempt = self->attempt;
  if (!attempt) return 0;
  {
    std::lock_guard<std::mutex> lock(attempt->mutex);
    // this was about the one before
    if (attempt->state == znr_attempt::kUnderWay) return 0;
  }

  znr_session_impl *session = nullptr;
  if (attempt->state == znr_attempt::kConnected) {
    self->attempt.reset();
    attempt->loop->Start();
    session = znr_session_create(std::move(attempt->session),
        wl_display_get_event_loop(self->display));
  }
  wl_signal_emit(
      &self->base.events.connected, session ? &session->base : nullptr);

  return 0;
}

static void
znr_remote_handle_new_peer(struct znr_remote_impl *self, uint64_t peer_id)
{
  auto peer_data = self->peer_manager->Get(peer_id);
  if (!peer_data) return;

  auto peer = znr_remote_peer_create(peer_data);
  wl_list_insert(&self->peer_list, &peer->link);
  wl_signal_emit(&self->base.events.new_peer, &peer->base);
}

static void
znr_remote_handle_peer_lost(struct znr_remote_impl *self, uint64_t peer_id)
{
  znr_remote_peer_impl *peer, *tmp;
  wl_list_for_each_safe (peer, tmp, &self->peer_list, link) {
    if (peer->proxy->id() != peer_id) continue;

    wl_list_remove(&peer->link);
    znr_remote_peer_destroy(peer);
    break;
  }
}

struct znr_remote *
znr_remote_create(wl_display *display)
{
  zen::remote::InitializeLogger(std::make_unique<LogSink>());
  wl_event_loop *loop = wl_display_get_event_loop(display);

  auto self = new znr_remote_impl();
  if (self == NULL) {
    zn_error("Failed to allocate memory");
    goto err;
  }

  self->display = display;
  wl_signal_init(&self->base.events.new_peer);
  wl_signal_init(&self->base.events.connected);
  wl_list_init(&self->peer_list);

  self->answer_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  self->answer_source = wl_event_loop_add_fd(loop, self->answer_fd,
      WL_EVENT_READABLE, znr_remote_handle_answer, self);

  self->peer_manager = zen::remote::server::CreatePeerManager(
      std::unique_ptr<zen::remote::ILoop>(new Loop(loop)));

  self->peer_manager->on_peer_discover.Connect(
      std::bind(znr_remote_handle_new_peer, self, std::placeholders::_1));
  self->peer_manager->on_peer_lost.Connect(
      std::bind(znr_remote_handle_peer_lost, self, std::placeholders::_1));

  return &self->base;

err:
  return nullptr;
}

void
znr_remote_destroy(znr_remote *parent)
{
  znr_remote_impl *self = zn_container_of(parent, self, base);

  znr_remote_connect(parent, nullptr, false);
  wl_event_source_remove(self->answer_source);
  close(self->answer_fd);

  wl_list_remove(&self->base.events.new_peer.listener_list);
  wl_list_remove(&self->base.events.connected.listener_list);
  wl_list_remove(&self->peer_list);

  delete self;
}
