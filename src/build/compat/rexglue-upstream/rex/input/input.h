// Fork header name on the upstream SDK: the fork's XInput-shaped pad types (rex::input::X_INPUT_*), which the game's
// scripted-input driver is written against. Host byte order here (the fork's were guest big-endian `be<>` because
// its input system copied them to the guest; upstream's drivers return rex::hid::PadState, and
// upstream_input_drivers.cpp converts). Only the members the game uses.
#pragma once
#include <cstdint>
#include <string>

#include <rex/kernel/types/status.h>

namespace rex {
using X_RESULT = rex::kernel::X_RESULT;
using X_STATUS = rex::kernel::X_STATUS;
}  // namespace rex

namespace rex::input {

enum X_INPUT_GAMEPAD_BUTTON : std::uint16_t {
  X_INPUT_GAMEPAD_DPAD_UP = 0x0001,
  X_INPUT_GAMEPAD_DPAD_DOWN = 0x0002,
  X_INPUT_GAMEPAD_DPAD_LEFT = 0x0004,
  X_INPUT_GAMEPAD_DPAD_RIGHT = 0x0008,
  X_INPUT_GAMEPAD_START = 0x0010,
  X_INPUT_GAMEPAD_BACK = 0x0020,
  X_INPUT_GAMEPAD_LEFT_THUMB = 0x0040,
  X_INPUT_GAMEPAD_RIGHT_THUMB = 0x0080,
  X_INPUT_GAMEPAD_LEFT_SHOULDER = 0x0100,
  X_INPUT_GAMEPAD_RIGHT_SHOULDER = 0x0200,
  X_INPUT_GAMEPAD_GUIDE = 0x0400,
  X_INPUT_GAMEPAD_A = 0x1000,
  X_INPUT_GAMEPAD_B = 0x2000,
  X_INPUT_GAMEPAD_X = 0x4000,
  X_INPUT_GAMEPAD_Y = 0x8000,
};

enum X_INPUT_KEYSTROKE_FLAGS : std::uint16_t {
  X_INPUT_KEYSTROKE_KEYDOWN = 0x0001,
  X_INPUT_KEYSTROKE_KEYUP = 0x0002,
  X_INPUT_KEYSTROKE_REPEAT = 0x0004,
};

// A host value read the way the fork's be<T> was (`.get()`), so call sites written for the fork compile unchanged.
template <typename T>
struct HostValue {
  T value{};
  HostValue() = default;
  HostValue(T v) : value(v) {}
  HostValue& operator=(T v) {
    value = v;
    return *this;
  }
  operator T() const { return value; }
  T get() const { return value; }
};

struct X_INPUT_GAMEPAD {
  HostValue<std::uint16_t> buttons;
  std::uint8_t left_trigger = 0;
  std::uint8_t right_trigger = 0;
  HostValue<std::int16_t> thumb_lx;
  HostValue<std::int16_t> thumb_ly;
  HostValue<std::int16_t> thumb_rx;
  HostValue<std::int16_t> thumb_ry;
};

struct X_INPUT_STATE {
  HostValue<std::uint32_t> packet_number;
  X_INPUT_GAMEPAD gamepad;
};

struct X_INPUT_VIBRATION {
  HostValue<std::uint16_t> left_motor_speed;
  HostValue<std::uint16_t> right_motor_speed;
};

struct X_INPUT_CAPABILITIES {
  std::uint8_t type = 0;
  std::uint8_t sub_type = 0;
  HostValue<std::uint16_t> flags;
  X_INPUT_GAMEPAD gamepad;
  X_INPUT_VIBRATION vibration;
};

struct X_INPUT_KEYSTROKE {
  HostValue<std::uint16_t> virtual_key;
  HostValue<std::uint16_t> unicode;
  HostValue<std::uint16_t> flags;
  std::uint8_t user_index = 0;
  std::uint8_t hid_code = 0;
};

enum class DeviceId : std::uint64_t {};

struct DeviceInfo {
  DeviceId id{};
  std::string name;
  bool synthetic = false;
};

}  // namespace rex::input

// The fork defined these as global macros; the game's driver code names them unqualified.
using rex::kernel::X_ERROR_DEVICE_NOT_CONNECTED;
using rex::kernel::X_ERROR_EMPTY;
using rex::kernel::X_ERROR_SUCCESS;
using rex::kernel::X_STATUS_SUCCESS;
