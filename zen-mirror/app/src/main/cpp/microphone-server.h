#pragma once

#include <atomic>
#include <thread>

namespace zen::mirror {

/**
 * Streams the headset's microphone to the PC: for voice typing and, as an
 * ordinary microphone, for any app there.
 *
 * Listens on 127.0.0.1:kPort (the PC reaches it with
 * `adb forward tcp:50052 tcp:50052`). While a client is connected the
 * microphone is open and raw audio is sent: 16 kHz, mono, signed 16-bit
 * little-endian. All clients get the same. The microphone closes when the last
 * one disconnects, so the headset only listens while the PC asks it to.
 */
class MicrophoneServer {
 public:
  static constexpr int kPort = 50052;
  static constexpr int kSampleRate = 16000;

  MicrophoneServer() = default;
  ~MicrophoneServer();

  void Start();
  void Stop();

 private:
  void Run();
  void Serve(int listen_fd, int client);

  std::thread thread_;
  std::atomic<bool> running_{false};
  std::atomic<int> listen_fd_{-1};
};

}  // namespace zen::mirror
