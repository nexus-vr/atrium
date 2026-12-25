#pragma once

#include "core/common.h"
#include "zen-remote/server/xr-input-poller.h"

namespace zen::remote::server {

class XrInputPoller final : public IXrInputPoller {
 public:
  DISABLE_MOVE_AND_COPY(XrInputPoller);
  XrInputPoller(std::string host_port, std::unique_ptr<ILoop> loop);
  ~XrInputPoller();

  bool Start();

 private:
  void Run();
  void HandleWakeup(int fd);

  const std::string host_port_;
  std::unique_ptr<ILoop> loop_;

  std::thread thread_;
  std::atomic<bool> running_{false};

  std::mutex mutex_;
  XrInputState latest_;  // guarded by mutex_
  uint64_t emitted_sequence_ = 0;

  int pipe_[2] = {-1, -1};
  std::unique_ptr<FdSource> wakeup_source_;
};

}  // namespace zen::remote::server
