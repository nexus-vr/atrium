#include "speaker-server.h"

#include <aaudio/AAudio.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>

#include "logger.h"

namespace zen::mirror {

namespace {

constexpr size_t kSamplesPerMs =
    SpeakerServer::kSampleRate * SpeakerServer::kChannels / 1000;
constexpr size_t kRingSamples = 500 * kSamplesPerMs;  // room for 500 ms
constexpr size_t kStartSamples = 40 * kSamplesPerMs;  // buffer before playing
constexpr size_t kMaxSamples = 150 * kSamplesPerMs;   // more = PC got ahead
constexpr size_t kTrimToSamples = 60 * kSamplesPerMs;

aaudio_data_callback_result_t
DataCallback(
    AAudioStream * /*stream*/, void *user_data, void *audio, int32_t frames)
{
  static_cast<SpeakerServer *>(user_data)->Fill(
      static_cast<int16_t *>(audio), frames);
  return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

AAudioStream *
OpenSpeaker(SpeakerServer *server)
{
  AAudioStreamBuilder *builder = nullptr;
  if (AAudio_createStreamBuilder(&builder) != AAUDIO_OK) return nullptr;

  AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
  AAudioStreamBuilder_setSampleRate(builder, SpeakerServer::kSampleRate);
  AAudioStreamBuilder_setChannelCount(builder, SpeakerServer::kChannels);
  AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_I16);
  AAudioStreamBuilder_setUsage(builder, AAUDIO_USAGE_MEDIA);
  AAudioStreamBuilder_setContentType(builder, AAUDIO_CONTENT_TYPE_MUSIC);
  AAudioStreamBuilder_setPerformanceMode(
      builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
  AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);
  AAudioStreamBuilder_setDataCallback(builder, DataCallback, server);

  AAudioStream *stream = nullptr;
  aaudio_result_t result = AAudioStreamBuilder_openStream(builder, &stream);
  AAudioStreamBuilder_delete(builder);
  if (result != AAUDIO_OK) {
    LOG_ERROR("Speaker: failed to open (%s)",
        AAudio_convertResultToText(result));
    return nullptr;
  }

  if (AAudioStream_getSampleRate(stream) != SpeakerServer::kSampleRate ||
      AAudioStream_getChannelCount(stream) != SpeakerServer::kChannels ||
      AAudioStream_getFormat(stream) != AAUDIO_FORMAT_PCM_I16) {
    LOG_ERROR("Speaker: unsupported format (%d Hz, %d channels)",
        AAudioStream_getSampleRate(stream),
        AAudioStream_getChannelCount(stream));
    AAudioStream_close(stream);
    return nullptr;
  }

  if (AAudioStream_requestStart(stream) != AAUDIO_OK) {
    LOG_ERROR("Speaker: failed to start");
    AAudioStream_close(stream);
    return nullptr;
  }

  return stream;
}

}  // namespace

SpeakerServer::~SpeakerServer() { Stop(); }

void
SpeakerServer::Start()
{
  if (running_.exchange(true)) return;
  ring_.assign(kRingSamples, 0);
  thread_ = std::thread([this] { Run(); });
}

void
SpeakerServer::Stop()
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
SpeakerServer::Push(const int16_t *samples, size_t count)
{
  std::lock_guard<std::mutex> lock(mutex_);
  for (size_t i = 0; i < count; i++) {
    if (size_ == kRingSamples) {  // full: drop the oldest frame
      read_ = (read_ + kChannels) % kRingSamples;
      size_ -= kChannels;
    }
    ring_[(read_ + size_) % kRingSamples] = samples[i];
    size_++;
  }
  if (size_ > kMaxSamples) {  // too far behind the PC: catch up
    size_t drop = size_ - kTrimToSamples;
    drop -= drop % kChannels;
    read_ = (read_ + drop) % kRingSamples;
    size_ -= drop;
  }
}

void
SpeakerServer::Fill(int16_t *out, int32_t frames)
{
  size_t wanted = static_cast<size_t>(frames) * kChannels;
  size_t copied = 0;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!primed_ && size_ >= kStartSamples) primed_ = true;
    if (primed_) {
      copied = std::min(wanted, size_);
      for (size_t i = 0; i < copied; i++) {
        out[i] = ring_[(read_ + i) % kRingSamples];
      }
      read_ = (read_ + copied) % kRingSamples;
      size_ -= copied;
      if (size_ == 0) primed_ = false;  // ran dry: buffer up again
    }
  }
  std::fill(out + copied, out + wanted, 0);
}

void
SpeakerServer::Run()
{
  int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) {
    LOG_ERROR("Speaker: socket failed: %s", strerror(errno));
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
    LOG_ERROR("Speaker: cannot listen on port %d: %s", kPort, strerror(errno));
    close(fd);
    return;
  }
  listen_fd_ = fd;
  LOG_INFO("Speaker: ready on port %d", kPort);

  while (running_) {
    int client = accept4(fd, nullptr, nullptr, SOCK_CLOEXEC);
    if (client < 0) {
      if (errno == EINTR) continue;
      break;  // closed by Stop()
    }
    setsockopt(client, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
    Serve(client);
    close(client);
  }

  int remaining = listen_fd_.exchange(-1);
  if (remaining >= 0) close(remaining);
}

void
SpeakerServer::Serve(int client)
{
  {
    std::lock_guard<std::mutex> lock(mutex_);
    read_ = size_ = 0;
    primed_ = false;
  }
  AAudioStream *stream = OpenSpeaker(this);
  if (stream == nullptr) return;
  LOG_INFO("Speaker: playing the PC's sound");

  // 10 ms reads; an odd byte left over waits for the next read
  std::vector<char> buffer(10 * kSamplesPerMs * sizeof(int16_t) + 1);
  size_t pending = 0;
  while (running_) {
    ssize_t got = recv(client, buffer.data() + pending, buffer.size() - pending, 0);
    if (got < 0 && errno == EINTR) continue;
    if (got <= 0) break;  // the PC went away
    pending += got;
    size_t whole = pending - pending % sizeof(int16_t);
    Push(reinterpret_cast<const int16_t *>(buffer.data()),
        whole / sizeof(int16_t));
    if (pending > whole) buffer[0] = buffer[whole];
    pending -= whole;
  }

  AAudioStream_requestStop(stream);
  AAudioStream_close(stream);
  LOG_INFO("Speaker: stopped");
}

}  // namespace zen::mirror
