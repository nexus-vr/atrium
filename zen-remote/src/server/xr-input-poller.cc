#include "server/xr-input-poller.h"

#include "core/logger.h"
#include "core/xr-input-convert.h"
#include "server/session.h"
#include "xr-input.grpc.pb.h"

namespace zen::remote::server {

namespace {
// The headset makes a new sample every display frame (72-90 Hz). Polling
// much faster than that keeps the wait between a sample being made and the
// desktop seeing it short and even, which is what makes dragging smooth.
// Each poll is a tiny request over USB.
constexpr auto kPollInterval = std::chrono::microseconds(4000);
constexpr auto kStatsInterval = std::chrono::seconds(10);
constexpr auto kRetryInterval = std::chrono::milliseconds(250);
constexpr auto kRequestTimeout = std::chrono::milliseconds(200);
}  // namespace

XrInputPoller::XrInputPoller(std::string host_port, std::unique_ptr<ILoop> loop)
    : host_port_(std::move(host_port)), loop_(std::move(loop))
{
}

bool
XrInputPoller::Start()
{
  if (pipe2(pipe_, O_CLOEXEC | O_NONBLOCK) == -1) return false;

  wakeup_source_ = std::make_unique<FdSource>();
  wakeup_source_->fd = pipe_[0];
  wakeup_source_->mask = FdSource::kReadable;
  wakeup_source_->callback = [this](int fd, uint32_t /*mask*/) {
    HandleWakeup(fd);
  };
  loop_->AddFd(wakeup_source_.get());

  running_ = true;
  thread_ = std::thread([this] { Run(); });
  return true;
}

XrInputPoller::~XrInputPoller()
{
  running_ = false;
  if (thread_.joinable()) thread_.join();

  if (wakeup_source_) loop_->RemoveFd(wakeup_source_.get());

  if (pipe_[0] != -1) close(pipe_[0]);
  if (pipe_[1] != -1) close(pipe_[1]);
}

void
XrInputPoller::Run()
{
  grpc::ChannelArguments args;
  args.SetString(GRPC_ARG_OPTIMIZATION_TARGET, "latency");
  auto channel = grpc::CreateCustomChannel(
      host_port_, grpc::InsecureChannelCredentials(), args);
  auto stub = XrInputService::NewStub(channel);

  uint64_t last_sequence = 0;
  bool warned = false;

  // Rates are logged now and then, so input smoothness can be checked.
  auto stats_start = std::chrono::steady_clock::now();
  uint32_t stats_polls = 0, stats_samples = 0;
  std::chrono::microseconds stats_rtt_total{0}, stats_rtt_max{0};

  while (running_) {
    auto next = std::chrono::steady_clock::now() + kPollInterval;

    grpc::ClientContext context;
    context.set_deadline(std::chrono::system_clock::now() + kRequestTimeout);
    XrInputGetRequest request;
    XrInputStateMessage response;

    auto sent = std::chrono::steady_clock::now();
    auto status = stub->Get(&context, request, &response);
    auto rtt = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - sent);

    if (!status.ok()) {
      // Older headset apps do not implement XrInputService; keep quiet after
      // the first warning and retry slowly.
      if (!warned) {
        LOG_WARN("XR input unavailable: %s", status.error_message().c_str());
        warned = true;
      }
      std::this_thread::sleep_for(kRetryInterval);
      continue;
    }
    warned = false;

    stats_polls++;
    stats_rtt_total += rtt;
    if (rtt > stats_rtt_max) stats_rtt_max = rtt;
    auto now = std::chrono::steady_clock::now();
    if (now - stats_start >= kStatsInterval) {
      float seconds = std::chrono::duration<float>(now - stats_start).count();
      LOG_INFO("XR input: %.0f samples/s, %.0f polls/s, round trip avg %.1f ms "
               "max %.1f ms",
          stats_samples / seconds, stats_polls / seconds,
          stats_rtt_total.count() / 1000.f / stats_polls,
          stats_rtt_max.count() / 1000.f);
      stats_start = now;
      stats_polls = stats_samples = 0;
      stats_rtt_total = stats_rtt_max = std::chrono::microseconds{0};
    }

    if (response.sequence() != last_sequence) {
      last_sequence = response.sequence();
      stats_samples++;
      {
        std::lock_guard<std::mutex> lock(mutex_);
        latest_ = XrInputStateFromMessage(response);
      }
      uint8_t byte = 1;
      // EAGAIN means a wakeup is already pending; that is fine.
      [[maybe_unused]] auto ret = write(pipe_[1], &byte, sizeof(byte));
    }

    std::this_thread::sleep_until(next);
  }
}

void
XrInputPoller::HandleWakeup(int fd)
{
  uint8_t buffer[64];
  while (read(fd, buffer, sizeof(buffer)) > 0) {
  }

  XrInputState state;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    state = latest_;
  }

  if (state.sequence == emitted_sequence_) return;
  emitted_sequence_ = state.sequence;

  on_input(state);
}

std::unique_ptr<IXrInputPoller>
CreateXrInputPoller(std::shared_ptr<ISession>& session_base,
    std::unique_ptr<ILoop> loop)
{
  auto session = std::dynamic_pointer_cast<Session>(session_base);
  if (!session || session->host_port().empty()) return nullptr;

  auto poller =
      std::make_unique<XrInputPoller>(session->host_port(), std::move(loop));
  if (!poller->Start()) return nullptr;

  return poller;
}

}  // namespace zen::remote::server
