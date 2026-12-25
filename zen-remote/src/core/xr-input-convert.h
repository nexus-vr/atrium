#pragma once

#include "xr-input.pb.h"
#include "zen-remote/xr-input.h"

namespace zen::remote {

inline void
XrPoseToMessage(const XrPose &pose, XrPoseMessage *message)
{
  message->set_position_x(pose.position[0]);
  message->set_position_y(pose.position[1]);
  message->set_position_z(pose.position[2]);
  message->set_orientation_x(pose.orientation[0]);
  message->set_orientation_y(pose.orientation[1]);
  message->set_orientation_z(pose.orientation[2]);
  message->set_orientation_w(pose.orientation[3]);
}

inline XrPose
XrPoseFromMessage(const XrPoseMessage &message)
{
  XrPose pose;
  pose.position[0] = message.position_x();
  pose.position[1] = message.position_y();
  pose.position[2] = message.position_z();
  pose.orientation[0] = message.orientation_x();
  pose.orientation[1] = message.orientation_y();
  pose.orientation[2] = message.orientation_z();
  pose.orientation[3] = message.orientation_w();
  return pose;
}

inline void
XrPointerToMessage(const XrPointer &pointer, XrPointerMessage *message)
{
  message->set_active(pointer.active);
  message->set_source(static_cast<uint32_t>(pointer.source));
  XrPoseToMessage(pointer.aim, message->mutable_aim());
  message->set_select(pointer.select);
  message->set_squeeze(pointer.squeeze);
  message->set_thumbstick_x(pointer.thumbstick[0]);
  message->set_thumbstick_y(pointer.thumbstick[1]);
  message->set_buttons(pointer.buttons);
}

inline XrPointer
XrPointerFromMessage(const XrPointerMessage &message)
{
  XrPointer pointer;
  pointer.active = message.active();
  pointer.source = static_cast<XrPointerSource>(message.source());
  pointer.aim = XrPoseFromMessage(message.aim());
  pointer.select = message.select();
  pointer.squeeze = message.squeeze();
  pointer.thumbstick[0] = message.thumbstick_x();
  pointer.thumbstick[1] = message.thumbstick_y();
  pointer.buttons = message.buttons();
  return pointer;
}

inline void
XrInputStateToMessage(const XrInputState &state, XrInputStateMessage *message)
{
  message->set_sequence(state.sequence);
  XrPointerToMessage(state.hands[0], message->mutable_left());
  XrPointerToMessage(state.hands[1], message->mutable_right());
  message->set_head_valid(state.head_valid);
  XrPoseToMessage(state.head, message->mutable_head());
}

inline XrInputState
XrInputStateFromMessage(const XrInputStateMessage &message)
{
  XrInputState state;
  state.sequence = message.sequence();
  state.hands[0] = XrPointerFromMessage(message.left());
  state.hands[1] = XrPointerFromMessage(message.right());
  state.head_valid = message.head_valid();
  state.head = XrPoseFromMessage(message.head());
  return state;
}

}  // namespace zen::remote
