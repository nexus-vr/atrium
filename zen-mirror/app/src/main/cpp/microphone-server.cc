#include "microphone-server.h"

#include <aaudio/AAudio.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <vector>

#include "logger.h"

namespace zen::mirror {

namespace {

constexpr int32_t kFramesPerRead = 320;  // 20 ms

/** Sends everything or fails (the PC went away). */
bool
SendAll(int fd, const void *data, size_t size)
{
  auto bytes = static_cast<const char *>(data);
  while (size > 0) {
    ssize_t sent = send(fd, bytes, size, MSG_NOSIGNAL);
    if (sent < 0 && errno == EINTR) continue;
    if (sent <= 0) return false;
    bytes += sent;
    size -= sent;
  }
  return true;
}

int
Accept(int listen_fd)
{
  int client = accept4(listen_fd, nullptr, nullptr, SOCK_CLOEXEC);
  int on = 1;
  if (client >= 0)
    setsockopt(client, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
  return client;
}

bool
IsReady(int fd, short event)
{
  pollfd poll_fd{fd, event, 0};
  return poll(&poll_fd, 1, 0) > 0;
}

AAudioStream *
OpenMicrophone()
{
  AAudioStreamBuilder *builder = nullptr;
  if (AAudio_createStreamBuilder(&builder) != AAUDIO_OK) return nullptr;

  AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_INPUT);
  AAudioStreamBuilder_setSampleRate(builder, MicrophoneServer::kSampleRate);
  AAudioStreamBuilder_setChannelCount(builder, 1);
  AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_I16);
  AAudioStreamBuilder_setInputPreset(
      builder, AAUDIO_INPUT_PRESET_VOICE_RECOGNITION);
  AAudioStreamBuilder_setPerformanceMode(
      builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
  AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);

  AAudioStream *stream = nullptr;
  aaudio_result_t result = AAudioStreamBuilder_openStream(builder, &stream);
  AAudioStreamBuilder_delete(builder);
  if (result != AAUDIO_OK) {
    LOG_ERROR("Microphone: failed to open (%s); is RECORD_AUDIO granted?",
        AAudio_convertResultToText(result));
    return nullptr;
  }

  if (AAudioStream_getSampleRate(stream) != MicrophoneServer::kSampleRate ||
      AAudioStream_getChannelCount(stream) != 1 ||
      AAudioStream_getFormat(stream) != AAUDIO_FORMAT_PCM_I16) {
    LOG_ERROR("Microphone: unsupported format (%d Hz, %d channels)",
        AAudioStream_getSampleRate(stream),
        AAudioStream_getChannelCount(stream));
    AAudioStream_close(stream);
    return nullptr;
  }

  if (AAudioStream_requestStart(stream) != AAUDIO_OK) {
    LOG_ERROR("Microphone: failed to start");
    AAudioStream_close(stream);
    return nullptr;
  }

  return stream;
}

}  // namespace

MicrophoneServer::~MicrophoneServer() { Stop(); }

void
MicrophoneServer::Start()
{
  if (running_.exchange(true)) return;
  thread_ = std::thread([this] { Run(); });
}

void
MicrophoneServer::Stop()
{
  if (!running_.exchange(false)) return;
  int fd = listen_fd_.exchange(-1);
  if (fd >= 0) {
    shutdown(fd, SHUT_RDWR);  // wakes up accept()
    close(fd);
  }
  if (thread_.joinable()) thread_.join();
}

void
MicrophoneServer::Run()
{
  int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) {
    LOG_ERROR("Microphone: socket failed: %s", strerror(errno));
    return;
  }

  int on = 1;
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);

  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_port = htons(kPort);
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);  // only through adb

  if (bind(fd, reinterpret_cast<sockaddr *>(&address), sizeof address) < 0 ||
      listen(fd, 1) < 0) {
    LOG_ERROR("Microphone: cannot listen on port %d: %s", kPort,
        strerror(errno));
    close(fd);
    return;
  }
  listen_fd_ = fd;
  LOG_INFO("Microphone: ready on port %d", kPort);

  while (running_) {
    int client = Accept(fd);
    if (client < 0) {
      if (errno == EINTR) continue;
      break;  // closed by Stop()
    }
    Serve(fd, client);
  }

  int remaining = listen_fd_.exchange(-1);
  if (remaining >= 0) close(remaining);
}

void
MicrophoneServer::Serve(int listen_fd, int client)
{
  AAudioStream *stream = OpenMicrophone();
  if (stream == nullptr) {
    close(client);
    return;
  }
  LOG_INFO("Microphone: streaming to the PC");

  std::vector<int> clients{client};
  std::vector<int16_t> buffer(kFramesPerRead);
  while (running_ && !clients.empty()) {
    if (IsReady(listen_fd, POLLIN)) {
      int another = Accept(listen_fd);
      if (another >= 0) clients.push_back(another);
    }

    // 100 ms timeout so a stop request is noticed even if audio stalls
    aaudio_result_t frames = AAudioStream_read(
        stream, buffer.data(), kFramesPerRead, 100 * 1000 * 1000LL);
    if (frames < 0) {
      LOG_ERROR("Microphone: read failed (%s)",
          AAudio_convertResultToText(frames));
      break;
    }
    if (frames == 0) continue;
    for (auto it = clients.begin(); it != clients.end();) {
      // one that doesn't keep up misses this piece; the others don't wait
      if (!IsReady(*it, POLLOUT) ||
          SendAll(*it, buffer.data(), frames * sizeof(int16_t))) {
        ++it;
      } else {
        close(*it);
        it = clients.erase(it);
      }
    }
  }
  for (int fd : clients) close(fd);

  AAudioStream_requestStop(stream);
  AAudioStream_close(stream);
  LOG_INFO("Microphone: stopped");
}

}  // namespace zen::mirror
