#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

namespace zen::mirror {

/**
 * Plays the PC's desktop sound in the headset.
 *
 * Listens on 127.0.0.1:kPort (the PC reaches it with
 * `adb forward tcp:50053 tcp:50053`). A connected client sends raw audio:
 * 48 kHz, stereo, signed 16-bit little-endian. It is played with low latency;
 * if the PC gets ahead (clock drift, a hiccup), the oldest audio is dropped so
 * the delay stays small.
 */
class SpeakerServer {
 public:
  static constexpr int kPort = 50053;
  static constexpr int kSampleRate = 48000;
  static constexpr int kChannels = 2;

  SpeakerServer() = default;
  ~SpeakerServer();

  void Start();
  void Stop();

  /** Called by AAudio: fills `frames` frames of output. */
  void Fill(int16_t *out, int32_t frames);

 private:
  void Run();
  void Serve(int client);
  void Push(const int16_t *samples, size_t count);

  std::thread thread_;
  std::atomic<bool> running_{false};
  std::atomic<int> listen_fd_{-1};

  // Audio waiting to be played (interleaved samples), a ring buffer.
  std::mutex mutex_;
  std::vector<int16_t> ring_;
  size_t read_ = 0;
  size_t size_ = 0;
  bool primed_ = false;  // enough buffered to start playing smoothly
};

}  // namespace zen::mirror
