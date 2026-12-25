#include "pch.h"

#include "logger.h"
#include "openxr-action-source.h"
#include "openxr-util.h"

namespace zen::mirror {

namespace {

constexpr float kHandSelectCap = 0.7f;  // below the desktop's press threshold

void
CopyPose(const XrPosef &src, zen::remote::XrPose *dst)
{
  dst->position[0] = src.position.x;
  dst->position[1] = src.position.y;
  dst->position[2] = src.position.z;
  dst->orientation[0] = src.orientation.x;
  dst->orientation[1] = src.orientation.y;
  dst->orientation[2] = src.orientation.z;
  dst->orientation[3] = src.orientation.w;
}

bool
IsPoseValid(XrSpaceLocationFlags flags)
{
  constexpr XrSpaceLocationFlags kRequired =
      XR_SPACE_LOCATION_POSITION_VALID_BIT |
      XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
  return (flags & kRequired) == kRequired;
}

}  // namespace

OpenXRActionSource::~OpenXRActionSource()
{
  for (auto tracker : hand_tracker_) {
    if (tracker != XR_NULL_HANDLE && xrDestroyHandTrackerEXT_) {
      xrDestroyHandTrackerEXT_(tracker);
    }
  }

  for (auto space : aim_space_) {
    if (space != XR_NULL_HANDLE) xrDestroySpace(space);
  }

  if (view_space_ != XR_NULL_HANDLE) xrDestroySpace(view_space_);

  for (auto action : actions_) {
    xrDestroyAction(action);
  }

  if (action_set_ != XR_NULL_HANDLE) {
    xrDestroyActionSet(action_set_);
  }
}

bool
OpenXRActionSource::CreateAction(XrActionType type, const char *name,
    const char *localized_name, bool per_hand, XrAction *action)
{
  XrActionCreateInfo create_info{XR_TYPE_ACTION_CREATE_INFO};
  create_info.actionType = type;
  strcpy(create_info.actionName, name);
  strcpy(create_info.localizedActionName, localized_name);
  if (per_hand) {
    create_info.countSubactionPaths = uint32_t(hand_subaction_path_.size());
    create_info.subactionPaths = hand_subaction_path_.data();
  }

  IF_XR_FAILED (err, xrCreateAction(action_set_, &create_info, action)) {
    LOG_ERROR("Failed to create action %s: %s", name, err.c_str());
    return false;
  }

  actions_.push_back(*action);
  return true;
}

bool
OpenXRActionSource::Init()
{
  auto instance = context_->instance();

  {
    XrActionSetCreateInfo create_info{XR_TYPE_ACTION_SET_CREATE_INFO};
    strcpy(create_info.actionSetName, "zen");
    strcpy(create_info.localizedActionSetName, "zen");
    create_info.priority = 0;
    IF_XR_FAILED (err,
        xrCreateActionSet(instance, &create_info, &action_set_)) {
      LOG_ERROR("%s", err.c_str());
      return false;
    }
  }

  IF_XR_FAILED (err, xrStringToPath(instance, "/user/hand/left",
                         &hand_subaction_path_[(int)Hand::kLeft])) {
    LOG_ERROR("%s", err.c_str());
    return false;
  }
  IF_XR_FAILED (err, xrStringToPath(instance, "/user/hand/right",
                         &hand_subaction_path_[(int)Hand::kRight])) {
    LOG_ERROR("%s", err.c_str());
    return false;
  }

  // clang-format off
  if (!CreateAction(XR_ACTION_TYPE_POSE_INPUT, "aim", "Aim", true, &aim_pose_action_) ||
      !CreateAction(XR_ACTION_TYPE_FLOAT_INPUT, "select", "Select", true, &select_action_) ||
      !CreateAction(XR_ACTION_TYPE_FLOAT_INPUT, "squeeze", "Squeeze", true, &squeeze_action_) ||
      !CreateAction(XR_ACTION_TYPE_VECTOR2F_INPUT, "thumbstick", "Thumbstick", true, &thumbstick_action_) ||
      !CreateAction(XR_ACTION_TYPE_BOOLEAN_INPUT, "thumbstick_click", "Thumbstick Click", true, &thumbstick_click_action_) ||
      !CreateAction(XR_ACTION_TYPE_BOOLEAN_INPUT, "button_a", "A", false, &a_action_) ||
      !CreateAction(XR_ACTION_TYPE_BOOLEAN_INPUT, "button_b", "B", false, &b_action_) ||
      !CreateAction(XR_ACTION_TYPE_BOOLEAN_INPUT, "button_x", "X", false, &x_action_) ||
      !CreateAction(XR_ACTION_TYPE_BOOLEAN_INPUT, "button_y", "Y", false, &y_action_) ||
      !CreateAction(XR_ACTION_TYPE_BOOLEAN_INPUT, "menu", "Menu (Recenter)", false, &menu_action_) ||
      !CreateAction(XR_ACTION_TYPE_VIBRATION_OUTPUT, "vibrate_hand", "Vibrate Hand", true, &vibrate_action_)) {
    return false;
  }
  // clang-format on

  // Bind to the Touch controller profile (Quest 2 / Quest Pro).
  {
    struct Binding {
      XrAction action;
      const char *path;
    };
    // clang-format off
    const Binding bindings[] = {
        {aim_pose_action_, "/user/hand/left/input/aim/pose"},
        {aim_pose_action_, "/user/hand/right/input/aim/pose"},
        {select_action_, "/user/hand/left/input/trigger/value"},
        {select_action_, "/user/hand/right/input/trigger/value"},
        {squeeze_action_, "/user/hand/left/input/squeeze/value"},
        {squeeze_action_, "/user/hand/right/input/squeeze/value"},
        {thumbstick_action_, "/user/hand/left/input/thumbstick"},
        {thumbstick_action_, "/user/hand/right/input/thumbstick"},
        {thumbstick_click_action_, "/user/hand/left/input/thumbstick/click"},
        {thumbstick_click_action_, "/user/hand/right/input/thumbstick/click"},
        {a_action_, "/user/hand/right/input/a/click"},
        {b_action_, "/user/hand/right/input/b/click"},
        {x_action_, "/user/hand/left/input/x/click"},
        {y_action_, "/user/hand/left/input/y/click"},
        {menu_action_, "/user/hand/left/input/menu/click"},
        {vibrate_action_, "/user/hand/left/output/haptic"},
        {vibrate_action_, "/user/hand/right/output/haptic"},
    };
    // clang-format on

    std::vector<XrActionSuggestedBinding> suggested;
    for (auto &binding : bindings) {
      XrPath path;
      IF_XR_FAILED (err, xrStringToPath(instance, binding.path, &path)) {
        LOG_ERROR("%s: %s", binding.path, err.c_str());
        return false;
      }
      suggested.push_back({binding.action, path});
    }

    XrPath profile;
    IF_XR_FAILED (err, xrStringToPath(instance,
                           "/interaction_profiles/oculus/touch_controller",
                           &profile)) {
      LOG_ERROR("%s", err.c_str());
      return false;
    }

    XrInteractionProfileSuggestedBinding suggested_bindings{
        XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    suggested_bindings.interactionProfile = profile;
    suggested_bindings.countSuggestedBindings = (uint32_t)suggested.size();
    suggested_bindings.suggestedBindings = suggested.data();
    IF_XR_FAILED (err,
        xrSuggestInteractionProfileBindings(instance, &suggested_bindings)) {
      LOG_ERROR("%s", err.c_str());
      return false;
    }
  }

  // Spaces that follow each controller's aim ray, and the head.
  for (auto hand : {Hand::kLeft, Hand::kRight}) {
    XrActionSpaceCreateInfo create_info{XR_TYPE_ACTION_SPACE_CREATE_INFO};
    create_info.action = aim_pose_action_;
    create_info.subactionPath = hand_subaction_path_[(int)hand];
    create_info.poseInActionSpace = Math::ToXrPosef(
        glm::vec3(0), glm::quat_identity<float, glm::packed_highp>());
    IF_XR_FAILED (err, xrCreateActionSpace(context_->session(), &create_info,
                           &aim_space_[(int)hand])) {
      LOG_ERROR("%s", err.c_str());
      return false;
    }
  }

  {
    XrReferenceSpaceCreateInfo create_info{
        XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    create_info.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    create_info.poseInReferenceSpace = Math::ToXrPosef(
        glm::vec3(0), glm::quat_identity<float, glm::packed_highp>());
    IF_XR_FAILED (err, xrCreateReferenceSpace(
                           context_->session(), &create_info, &view_space_)) {
      LOG_ERROR("%s", err.c_str());
      return false;
    }
  }

  {
    XrSessionActionSetsAttachInfo attach_info{
        XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    attach_info.countActionSets = 1;
    attach_info.actionSets = &action_set_;
    IF_XR_FAILED (err,
        xrAttachSessionActionSets(context_->session(), &attach_info)) {
      LOG_ERROR("%s", err.c_str());
      return false;
    }
  }

  if (context_->hand_tracking_enabled() && !InitHandTracking()) {
    // Not fatal: controllers keep working.
    LOG_WARN("Hand tracking could not be started; using controllers only");
  }

  return true;
}

bool
OpenXRActionSource::InitHandTracking()
{
  auto instance = context_->instance();

  if (XR_FAILED(xrGetInstanceProcAddr(instance, "xrCreateHandTrackerEXT",
          (PFN_xrVoidFunction *)&xrCreateHandTrackerEXT_)) ||
      XR_FAILED(xrGetInstanceProcAddr(instance, "xrDestroyHandTrackerEXT",
          (PFN_xrVoidFunction *)&xrDestroyHandTrackerEXT_)) ||
      XR_FAILED(xrGetInstanceProcAddr(instance, "xrLocateHandJointsEXT",
          (PFN_xrVoidFunction *)&xrLocateHandJointsEXT_))) {
    xrCreateHandTrackerEXT_ = nullptr;
    xrDestroyHandTrackerEXT_ = nullptr;
    xrLocateHandJointsEXT_ = nullptr;
    return false;
  }

  for (auto hand : {Hand::kLeft, Hand::kRight}) {
    XrHandTrackerCreateInfoEXT create_info{
        XR_TYPE_HAND_TRACKER_CREATE_INFO_EXT};
    create_info.hand =
        hand == Hand::kLeft ? XR_HAND_LEFT_EXT : XR_HAND_RIGHT_EXT;
    create_info.handJointSet = XR_HAND_JOINT_SET_DEFAULT_EXT;
    IF_XR_FAILED (err, xrCreateHandTrackerEXT_(context_->session(),
                           &create_info, &hand_tracker_[(int)hand])) {
      LOG_WARN("%s", err.c_str());
      hand_tracker_[(int)hand] = XR_NULL_HANDLE;
      return false;
    }
  }

  LOG_INFO("Hand tracking started");
  return true;
}

float
OpenXRActionSource::GetFloat(XrAction action, XrPath subaction)
{
  XrActionStateGetInfo get_info{XR_TYPE_ACTION_STATE_GET_INFO};
  get_info.action = action;
  get_info.subactionPath = subaction;
  XrActionStateFloat state{XR_TYPE_ACTION_STATE_FLOAT};
  if (XR_FAILED(xrGetActionStateFloat(context_->session(), &get_info, &state)))
    return 0;
  return state.isActive ? state.currentState : 0;
}

bool
OpenXRActionSource::GetBool(XrAction action, XrPath subaction)
{
  XrActionStateGetInfo get_info{XR_TYPE_ACTION_STATE_GET_INFO};
  get_info.action = action;
  get_info.subactionPath = subaction;
  XrActionStateBoolean state{XR_TYPE_ACTION_STATE_BOOLEAN};
  if (XR_FAILED(
          xrGetActionStateBoolean(context_->session(), &get_info, &state)))
    return false;
  return state.isActive && state.currentState;
}

void
OpenXRActionSource::ReadController(
    Hand hand, XrTime time, zen::remote::XrPointer *pointer)
{
  auto subaction = hand_subaction_path_[(int)hand];

  XrActionStateGetInfo get_info{XR_TYPE_ACTION_STATE_GET_INFO};
  get_info.action = aim_pose_action_;
  get_info.subactionPath = subaction;
  XrActionStatePose pose_state{XR_TYPE_ACTION_STATE_POSE};
  if (XR_FAILED(xrGetActionStatePose(
          context_->session(), &get_info, &pose_state)) ||
      !pose_state.isActive) {
    return;
  }

  XrSpaceLocation location{XR_TYPE_SPACE_LOCATION};
  if (XR_FAILED(xrLocateSpace(
          aim_space_[(int)hand], context_->app_space(), time, &location)) ||
      !IsPoseValid(location.locationFlags)) {
    return;
  }

  pointer->active = true;
  pointer->source = zen::remote::XrPointerSource::kController;
  CopyPose(location.pose, &pointer->aim);
  pointer->select = GetFloat(select_action_, subaction);
  pointer->squeeze = GetFloat(squeeze_action_, subaction);

  {
    get_info.action = thumbstick_action_;
    XrActionStateVector2f stick{XR_TYPE_ACTION_STATE_VECTOR2F};
    if (XR_SUCCEEDED(xrGetActionStateVector2f(
            context_->session(), &get_info, &stick)) &&
        stick.isActive) {
      pointer->thumbstick[0] = stick.currentState.x;
      pointer->thumbstick[1] = stick.currentState.y;
    }
  }

  uint32_t buttons = 0;
  if (GetBool(thumbstick_click_action_, subaction))
    buttons |= zen::remote::kXrButtonThumbstick;
  if (hand == Hand::kRight) {
    if (GetBool(a_action_, XR_NULL_PATH)) buttons |= zen::remote::kXrButtonA;
    if (GetBool(b_action_, XR_NULL_PATH)) buttons |= zen::remote::kXrButtonB;
  } else {
    if (GetBool(x_action_, XR_NULL_PATH)) buttons |= zen::remote::kXrButtonX;
    if (GetBool(y_action_, XR_NULL_PATH)) buttons |= zen::remote::kXrButtonY;
    if (GetBool(menu_action_, XR_NULL_PATH))
      buttons |= zen::remote::kXrButtonMenu;
  }
  pointer->buttons = buttons;
}

void
OpenXRActionSource::ReadTrackedHand(Hand hand, XrTime time,
    zen::remote::XrPointer *pointer, bool *menu_gesture)
{
  auto tracker = hand_tracker_[(int)hand];
  if (tracker == XR_NULL_HANDLE || !xrLocateHandJointsEXT_) return;

  XrHandTrackingAimStateFB aim{XR_TYPE_HAND_TRACKING_AIM_STATE_FB};
  std::array<XrHandJointLocationEXT, XR_HAND_JOINT_COUNT_EXT> joints{};
  XrHandJointLocationsEXT locations{XR_TYPE_HAND_JOINT_LOCATIONS_EXT};
  locations.next = &aim;
  locations.jointCount = (uint32_t)joints.size();
  locations.jointLocations = joints.data();

  XrHandJointsLocateInfoEXT locate_info{XR_TYPE_HAND_JOINTS_LOCATE_INFO_EXT};
  locate_info.baseSpace = context_->app_space();
  locate_info.time = time;

  if (XR_FAILED(xrLocateHandJointsEXT_(tracker, &locate_info, &locations)) ||
      !locations.isActive) {
    return;
  }

  if (aim.status & XR_HAND_TRACKING_AIM_MENU_PRESSED_BIT_FB) {
    *menu_gesture = true;
  }

  auto last = hand_finger_[(int)hand];
  auto finger = hand_gestures_[(int)hand].Update(
      {(aim.status & XR_HAND_TRACKING_AIM_INDEX_PINCHING_BIT_FB) != 0,
          (aim.status & XR_HAND_TRACKING_AIM_MIDDLE_PINCHING_BIT_FB) != 0,
          (aim.status & XR_HAND_TRACKING_AIM_RING_PINCHING_BIT_FB) != 0,
          (aim.status & XR_HAND_TRACKING_AIM_LITTLE_PINCHING_BIT_FB) != 0},
      {aim.pinchStrengthIndex, aim.pinchStrengthMiddle, aim.pinchStrengthRing,
          aim.pinchStrengthLittle},
      time);
  hand_finger_[(int)hand] = finger;

  // The palm to the face: a pinch of the index finger is the headset's own
  // (its menu, or recentering), so the hand neither points nor clicks. The
  // ring finger opens the launcher; the ray stays where it was.
  const auto &palm = joints[XR_HAND_JOINT_PALM_EXT];
  bool points = (aim.status & XR_HAND_TRACKING_AIM_VALID_BIT_FB) &&
                !(aim.status & XR_HAND_TRACKING_AIM_SYSTEM_GESTURE_BIT_FB);
  if (finger == HandGestures::kRing && last != HandGestures::kRing) {
    hand_palm_up_[(int)hand] =
        IsPoseValid(palm.locationFlags) && IsPalmToFace(palm.pose, time);
  }
  bool launcher =
      finger == HandGestures::kRing && hand_palm_up_[(int)hand];
  if (points && !launcher) hand_aim_[(int)hand] = aim.aimPose;
  if (!points && !launcher) return;

  pointer->active = true;
  pointer->source = zen::remote::XrPointerSource::kHand;
  CopyPose(hand_aim_[(int)hand], &pointer->aim);
  // A full press only once the runtime recognises a pinch, so a hand that is
  // merely relaxing never clicks by accident.
  if (finger == HandGestures::kIndex)
    pointer->select = 1.0f;
  else if (finger == HandGestures::kNone)
    pointer->select = std::min(aim.pinchStrengthIndex, kHandSelectCap);

  // The other fingers are a controller's buttons (the desktop's
  // zen/xr-input.h says what each does).
  if (finger == HandGestures::kMiddle)
    pointer->buttons = zen::remote::kXrButtonThumbstick;
  else if (finger == HandGestures::kRing)
    pointer->buttons =
        launcher ? zen::remote::kXrButtonX : zen::remote::kXrButtonA;
  else if (finger == HandGestures::kLittle)
    pointer->buttons = zen::remote::kXrButtonB;
}

bool
OpenXRActionSource::IsPalmToFace(const XrPosef &palm, XrTime time)
{
  XrSpaceLocation head{XR_TYPE_SPACE_LOCATION};
  if (XR_FAILED(
          xrLocateSpace(view_space_, context_->app_space(), time, &head)) ||
      !IsPoseValid(head.locationFlags)) {
    return false;
  }
  glm::vec3 out = Math::ToGlm(palm.orientation) *
                  glm::vec3(0, -1, 0);  // +y is the back of the hand
  glm::vec3 to_face =
      Math::ToGlm(head.pose.position) - Math::ToGlm(palm.position);
  return glm::dot(out, glm::normalize(to_face)) > 0.6f;
}

bool
OpenXRActionSource::ReadHead(XrTime time, zen::remote::XrPose *pose)
{
  XrSpaceLocation location{XR_TYPE_SPACE_LOCATION};
  if (XR_FAILED(
          xrLocateSpace(view_space_, context_->app_space(), time, &location)) ||
      !IsPoseValid(location.locationFlags)) {
    return false;
  }
  CopyPose(location.pose, pose);
  return true;
}

void
OpenXRActionSource::Vibrate(Hand hand)
{
  XrHapticVibration vibration{XR_TYPE_HAPTIC_VIBRATION};
  vibration.amplitude = 0.5;
  vibration.duration = XR_MIN_HAPTIC_DURATION;
  vibration.frequency = XR_FREQUENCY_UNSPECIFIED;

  XrHapticActionInfo haptic_action_info{XR_TYPE_HAPTIC_ACTION_INFO};
  haptic_action_info.action = vibrate_action_;
  haptic_action_info.subactionPath = hand_subaction_path_[(int)hand];
  IF_XR_FAILED (err, xrApplyHapticFeedback(context_->session(),
                         &haptic_action_info,
                         (XrHapticBaseHeader *)&vibration)) {
    LOG_WARN("%s", err.c_str());
  }
}

void
OpenXRActionSource::Process()
{
  if (context_->is_session_running() == false) return;

  const XrActiveActionSet active_action_set{action_set_, XR_NULL_PATH};
  XrActionsSyncInfo sync_info{XR_TYPE_ACTIONS_SYNC_INFO};
  sync_info.countActiveActionSets = 1;
  sync_info.activeActionSets = &active_action_set;
  IF_XR_FAILED (err, xrSyncActions(context_->session(), &sync_info)) {
    LOG_ERROR("%s", err.c_str());
    loop_->Terminate();
    return;
  }

  // Poses are reported in the app space, which is shared with the desktop's
  // world coordinates. Wait until the first frame has created it.
  XrTime time = context_->last_display_time();
  if (time == 0 || context_->app_space() == XR_NULL_HANDLE) return;

  zen::remote::XrInputState state;
  bool menu_gesture = false;

  for (auto hand : {Hand::kLeft, Hand::kRight}) {
    auto *pointer = &state.hands[(int)hand];
    ReadController(hand, time, pointer);
    if (!pointer->active) {
      ReadTrackedHand(hand, time, pointer, &menu_gesture);
    }

    // A short buzz confirms each trigger click.
    bool select_down = pointer->active &&
                       pointer->source ==
                           zen::remote::XrPointerSource::kController &&
                       pointer->select > 0.75f;
    if (select_down && !select_was_down_[(int)hand]) Vibrate(hand);
    select_was_down_[(int)hand] = select_down;
  }

  // Recenter on the left controller's menu button, or the left-hand menu
  // pinch when using hands. (Holding the Meta button works too; see
  // OpenXREventSource.)
  bool recenter_down =
      (state.hands[(int)Hand::kLeft].buttons & zen::remote::kXrButtonMenu) ||
      menu_gesture;
  if (recenter_down && !recenter_was_down_) {
    context_->ResetAppSpace();
    recenter_was_down_ = recenter_down;
    return;  // poses are relative to the old space; skip this sample
  }
  recenter_was_down_ = recenter_down;

  state.head_valid = ReadHead(time, &state.head);
  state.sequence = ++sequence_;

  remote_->UpdateXrInput(state);
}

}  // namespace zen::mirror
