// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cerrno>
#include <cstdint>
#include <cstring>

namespace idroid::hostlink {

constexpr uint32_t kDeviceMotionMagic = 0x4d444449;
constexpr uint32_t kCompassMotionMagic = 0x4d434449;
constexpr uint32_t kKeyboardMagic = 0x424b4449;
constexpr uint32_t kGamepadMagic = 0x50474449;
constexpr uint32_t kGamepadDeviceMagic = 0x44474449;
constexpr uint32_t kMouseDeviceMagic = 0x444d4449;
constexpr uint32_t kMouseMagic = 0x524d4449;
constexpr uint32_t kPadTouchMagic = 0x54474449;

constexpr size_t kDeviceRecordSize = 20 + 40 + 128;


constexpr size_t record_size(uint32_t magic) {
  switch (magic) {
    case kCompassMotionMagic: return 80;
    case kDeviceMotionMagic: return 48;
    case kMouseMagic:
    case kGamepadMagic: return 32;
    case kPadTouchMagic: return 24;
    case kKeyboardMagic:
    case kMouseDeviceMagic:
    case kGamepadDeviceMagic: return kDeviceRecordSize;
    default: return 20;
  }
}



class PanelReader {
 public:
  template <typename Read>
  const uint8_t* next(Read read) {
    for (;;) {
      if (end_ - start_ >= 20) {
        const uint8_t* packet = data_ + start_;
        uint32_t magic;
        memcpy(&magic, packet, sizeof magic);
        const size_t size = record_size(magic);
        if (end_ - start_ >= size) {
          start_ += size;
          return packet;
        }
      }
      if (start_) {
        end_ -= start_;
        if (end_) memmove(data_, data_ + start_, end_);
        start_ = 0;
      }
      auto n = read(data_ + end_, sizeof data_ - end_);
      if (n < 0 && errno == EINTR) continue;
      if (n <= 0) return nullptr;
      end_ += static_cast<size_t>(n);
    }
  }

 private:
  uint8_t data_[512];
  size_t start_ = 0, end_ = 0;
};

}
