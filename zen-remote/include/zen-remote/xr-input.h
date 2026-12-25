#pragma once

#include <cstdint>

namespace zen::remote {

enum class XrPointerSource : uint32_t {
  kNone = 0,
  kController = 1,
  kHand = 2,
};

enum XrButton : uint32_t {
  kXrButtonA = 1 << 0,
  kXrButtonB = 1 << 1,
  kXrButtonX = 1 << 2,
  kXrButtonY = 1 << 3,
  kXrButtonMenu = 1 << 4,
  kXrButtonThumbstick = 1 << 5,
};

struct XrPose {
  float position[3] = {0, 0, 0};
  float orientation[4] = {0, 0, 0, 1};  // x, y, z, w
};

struct XrPointer {
  bool active = false;
  XrPointerSource source = XrPointerSource::kNone;
  XrPose aim;  // -Z of the aim orientation is the pointing direction
  float select = 0;
  float squeeze = 0;
  float thumbstick[2] = {0, 0};
  uint32_t buttons = 0;
};

struct XrInputState {
  uint64_t sequence = 0;
  XrPointer hands[2];  // 0: left, 1: right
  bool head_valid = false;
  XrPose head;
};

}  // namespace zen::remote
