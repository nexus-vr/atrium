#pragma once

#include "core/common.h"

namespace zen::remote::server {

struct AsyncGrpcCallerBase;

class AsyncGrpcQueue {
 public:
  DISABLE_MOVE_AND_COPY(AsyncGrpcQueue);
  AsyncGrpcQueue();
  ~AsyncGrpcQueue();

  void Push(std::unique_ptr<AsyncGrpcCallerBase> caller);

  void Start();

  void Terminate();

  inline uint32_t pending_count();

 private:
  std::thread thread_;
  std::shared_ptr<grpc::CompletionQueue> cq_;
  // shared with the completion thread, which outlives this object once
  // Terminate() lets it finish on its own
  std::shared_ptr<std::atomic_int32_t> pending_count_ =
      std::make_shared<std::atomic_int32_t>(0);

  bool enabled_ = false;
  std::mutex mtx_;
};

inline uint32_t
AsyncGrpcQueue::pending_count()
{
  return pending_count_->load();
}

}  // namespace zen::remote::server
