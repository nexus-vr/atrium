#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace zen::mirror {

/**
 * A bare hand's pinches: the thumb with one of the other fingers. One at a
 * time, from when the fingers meet until they part, so a finger that comes
 * along with another never presses anything of its own.
 *
 * The index finger clicks at once. The others wait a moment for it: many
 * people pinch with index and middle finger together.
 */
class HandGestures {
 public:
  enum Finger { kNone = -1, kIndex, kMiddle, kRing, kLittle };

  /**
   * @param pinching, strength of index, middle, ring and little finger, as the
   *        runtime sees them
   * @param time_ns of this sample
   * @return the finger whose pinch counts now
   */
  Finger Update(const std::array<bool, 4> &pinching,
      const std::array<float, 4> &strength, int64_t time_ns)
  {
    if (finger_ != kNone) {
      if (pinching[finger_]) return finger_;
      finger_ = kNone;
      settled_ = false;
    }

    int strongest = kNone;
    for (int i = kIndex; i <= kLittle; i++) {
      if (pinching[i] &&
          (strongest == kNone || strength[i] > strength[strongest]))
        strongest = i;
    }
    if (strongest == kNone) {
      settled_ = true;  // open hand: the next pinch is a new one
      candidate_ = kNone;
    } else if (settled_ && pinching[kIndex]) {
      finger_ = kIndex;
    } else if (settled_ && strongest != candidate_) {
      candidate_ = Finger(strongest);
      since_ns_ = time_ns;
    } else if (settled_ && time_ns - since_ns_ >= kSettleNs) {
      finger_ = candidate_;
    }
    return finger_;
  }

 private:
  static constexpr int64_t kSettleNs = 60 * 1000 * 1000;

  Finger finger_ = kNone;
  Finger candidate_ = kNone;
  int64_t since_ns_ = 0;
  bool settled_ = false;  // all fingers have been apart since the last pinch
};

}  // namespace zen::mirror
