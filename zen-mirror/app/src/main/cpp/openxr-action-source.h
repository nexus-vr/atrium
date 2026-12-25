#pragma once

#include <zen-remote/xr-input.h>

#include "hand-gestures.h"
#include "loop.h"
#include "openxr-context.h"

namespace zen::mirror {

/**
 * Reads the Touch controllers (and tracked hands when the controllers are put
 * down) every loop iteration and publishes them to the desktop through
 * zen-remote. Also owns the in-app recenter gesture.
 */
class OpenXRActionSource : public Loop::ISource {
 public:
  DISABLE_MOVE_AND_COPY(OpenXRActionSource);
  OpenXRActionSource(std::shared_ptr<OpenXRContext> context,
      std::shared_ptr<Loop> loop,
      std::shared_ptr<zen::remote::client::IRemote> remote)
      : context_(std::move(context)),
        loop_(std::move(loop)),
        remote_(std::move(remote))
  {
  }
  ~OpenXRActionSource();

  bool Init();
  void Process() override;

 private:
  enum class Hand { kLeft = 0, kRight = 1, kCount = 2 };

  bool CreateAction(XrActionType type, const char *name,
      const char *localized_name, bool per_hand, XrAction *action);
  bool InitHandTracking();

  void ReadController(Hand hand, XrTime time, zen::remote::XrPointer *pointer);
  void ReadTrackedHand(Hand hand, XrTime time, zen::remote::XrPointer *pointer,
      bool *menu_gesture);
  bool IsPalmToFace(const XrPosef &palm, XrTime time);
  bool ReadHead(XrTime time, zen::remote::XrPose *pose);
  void Vibrate(Hand hand);

  float GetFloat(XrAction action, XrPath subaction);
  bool GetBool(XrAction action, XrPath subaction);

  std::shared_ptr<OpenXRContext> context_;
  std::shared_ptr<Loop> loop_;
  std::shared_ptr<zen::remote::client::IRemote> remote_;

  XrActionSet action_set_{XR_NULL_HANDLE};
  XrAction aim_pose_action_{XR_NULL_HANDLE};
  XrAction select_action_{XR_NULL_HANDLE};
  XrAction squeeze_action_{XR_NULL_HANDLE};
  XrAction thumbstick_action_{XR_NULL_HANDLE};
  XrAction thumbstick_click_action_{XR_NULL_HANDLE};
  XrAction a_action_{XR_NULL_HANDLE};
  XrAction b_action_{XR_NULL_HANDLE};
  XrAction x_action_{XR_NULL_HANDLE};
  XrAction y_action_{XR_NULL_HANDLE};
  XrAction menu_action_{XR_NULL_HANDLE};
  XrAction vibrate_action_{XR_NULL_HANDLE};
  std::vector<XrAction> actions_;  // for cleanup

  std::array<XrPath, (size_t)Hand::kCount> hand_subaction_path_{};
  std::array<XrSpace, (size_t)Hand::kCount> aim_space_{};
  XrSpace view_space_{XR_NULL_HANDLE};

  // Hand tracking (XR_EXT_hand_tracking + XR_FB_hand_tracking_aim)
  PFN_xrCreateHandTrackerEXT xrCreateHandTrackerEXT_{nullptr};
  PFN_xrDestroyHandTrackerEXT xrDestroyHandTrackerEXT_{nullptr};
  PFN_xrLocateHandJointsEXT xrLocateHandJointsEXT_{nullptr};
  std::array<XrHandTrackerEXT, (size_t)Hand::kCount> hand_tracker_{};
  std::array<HandGestures, (size_t)Hand::kCount> hand_gestures_{};
  std::array<HandGestures::Finger, (size_t)Hand::kCount> hand_finger_{
      HandGestures::kNone, HandGestures::kNone};
  std::array<XrPosef, (size_t)Hand::kCount> hand_aim_{};  // while it was valid
  // a ring finger's pinch that began with the palm to the face
  std::array<bool, (size_t)Hand::kCount> hand_palm_up_{};

  std::array<bool, (size_t)Hand::kCount> select_was_down_{};
  bool recenter_was_down_ = false;
  uint64_t sequence_ = 0;
};

}  // namespace zen::mirror
