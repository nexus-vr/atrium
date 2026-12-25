#include "async-grpc-queue.h"

#include "async-grpc-caller.h"

namespace zen::remote::server {

AsyncGrpcQueue::~AsyncGrpcQueue() { Terminate(); }

AsyncGrpcQueue::AsyncGrpcQueue()
    : cq_(std::make_shared<grpc::CompletionQueue>())
{
}

void
AsyncGrpcQueue::Push(std::unique_ptr<AsyncGrpcCallerBase> caller)
{
  std::lock_guard<std::mutex> lock(mtx_);
  if (!enabled_) return;

  auto caller_raw = caller.release();

  caller_raw->Start(cq_.get());

  (*pending_count_)++;
}

void
AsyncGrpcQueue::Start()
{
  std::lock_guard<std::mutex> lock(mtx_);
  enabled_ = true;

  if (thread_.joinable()) return;

  // Captures only what it owns: Terminate() detaches this thread, and it may
  // drain the last calls after the queue (and its channel) are gone. It used
  // to update a counter in the freed queue, corrupting memory when the
  // headset's connection dropped.
  thread_ = std::thread([cq = cq_, pending_count = pending_count_] {
    void *tag;
    bool ok = false;

    while (cq->Next(&tag, &ok)) {
      auto caller = static_cast<AsyncGrpcCallerBase *>(tag);

      caller->Finish();

      delete caller;

      (*pending_count)--;
    }
  });
}

void
AsyncGrpcQueue::Terminate()
{
  std::lock_guard<std::mutex> lock(mtx_);
  if (enabled_ == false) return;
  enabled_ = false;

  if (!thread_.joinable()) return;

  cq_->Shutdown();

  thread_.detach();
}

}  // namespace zen::remote::server
