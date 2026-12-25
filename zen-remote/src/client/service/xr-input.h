#pragma once

#include "client/service/async-service.h"
#include "core/common.h"
#include "xr-input.grpc.pb.h"

namespace zen::remote::client {
class Remote;
}

namespace zen::remote::client::service {

class XrInputServiceImpl final : public XrInputService::Service,
                                 public IAsyncService {
 public:
  DISABLE_MOVE_AND_COPY(XrInputServiceImpl);
  XrInputServiceImpl() = delete;
  XrInputServiceImpl(Remote* remote);

  void Register(grpc::ServerBuilder& builder) override;

  void Listen(grpc::ServerCompletionQueue* completion_queue) override;

  grpc::Status Get(grpc::ServerContext* context,
      const XrInputGetRequest* request,
      XrInputStateMessage* response) override;

 private:
  XrInputService::AsyncService async_;
  Remote* remote_;
};

}  // namespace zen::remote::client::service
