




#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace idroid::acm {



constexpr uint32_t kRatchetStateSize = 0x200;








constexpr uint32_t kUnsatisfiedPasscode[] = {0, 1, 1, 1, 4, 0};





inline bool device_owner_policy(const void* request, size_t size) {
  constexpr size_t kName = 8 + 16;
  constexpr char kPrefix[] = "DeviceOwnerAuthentication";
  if (size <= kName) return false;
  const auto* name = static_cast<const char*>(request) + kName;
  return memchr(name, 0, size - kName) && !strncmp(name, kPrefix, sizeof kPrefix - 1);
}







inline bool absent_env_variable(const void* request, size_t size) {
  if (size < 8 + 4) return false;
  uint32_t id = 0;
  memcpy(&id, static_cast<const uint8_t*>(request) + 8, 4);
  return id == 16 || id == 20;
}










inline bool sep_control(const void* request, size_t size, uint32_t& length) {
  const auto* in = static_cast<const uint8_t*>(request);
  size_t at = 8 + 16;
  auto word = [&](uint32_t& v) {
    if (size < 4 || at > size - 4) return false;
    memcpy(&v, in + at, 4);
    at += 4;
    return true;
  };
  uint32_t parameters = 0, input = 0;
  if (!word(parameters)) return false;
  for (uint32_t i = 0; i < parameters; ++i) {
    uint32_t type = 0, bytes = 0;
    if (!word(type) || !word(bytes) || bytes > size - at) return false;
    at += bytes;
  }
  if (!word(input) || input > size - at) return false;
  length = 0;
  if (input == 12) {
    uint32_t code = 0, operation = 0;
    if (!word(code) || !word(operation)) return false;
    if (code == 1 && operation == 2) length = kRatchetStateSize;
  }
  return true;
}

}
