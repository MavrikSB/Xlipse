// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <cstdint>

namespace idroid::avc {
inline constexpr unsigned kAvc = 1, kHevc = 2;

constexpr bool admitted(uint8_t reply, unsigned codec) {
  return (reply & ~(kAvc | kHevc)) == 0x80 && (reply & codec);
}
inline unsigned requested = 0;
inline std::atomic<unsigned> registered{0};
inline constexpr char kService[] = "/usr/libexec/videocodecd";
inline constexpr char kDevice[] = "/dev/idroid-avc";
inline constexpr char kHevcDevice[] = "/dev/idroid-hevc";




inline constexpr uint64_t kCacheFingerprint = 0x8f9fb4f80a791a26ull;  
inline constexpr uintptr_t kRegistration = 0x18e93db08;
inline constexpr uintptr_t kFactory = 0x245fc5234;
inline constexpr uintptr_t kHevcFactory = 0x246181c98;
inline constexpr uintptr_t kResolve = 0x18046058c;


int create(unsigned codec, void* allocator, void** decoder);
int create_hevc(unsigned codec, void* allocator, void** decoder);
}  
