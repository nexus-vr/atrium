#include "client/service/xr-input.h"

#include "client/remote.h"
#include "client/service/async-service-caller.h"
#include "core/xr-input-convert.h"

namespace zen::remote::client::service {

XrInputServiceImpl::XrInputServiceImpl(Remote* remote) : remote_(remote) {}

void
XrInputServiceImpl::Register(grpc::ServerBuilder& builder)
{
  builder.RegisterService(&async_);
}

void
XrInputServiceImpl::Listen(grpc::ServerCompletionQueue* completion_queue)
{
  AsyncServiceCaller<&XrInputService::AsyncService::RequestGet,
      &XrInputServiceImpl::Get>::Listen(&async_, this, completion_queue,
      remote_);
}

grpc::Status
XrInputServiceImpl::Get(grpc::ServerContext* /*context*/,
    const XrInputGetRequest* /*request*/, XrInputStateMessage* response)
{
  XrInputStateToMessage(remote_->xr_input(), response);
  return grpc::Status::OK;
}

}  // namespace zen::remote::client::service
