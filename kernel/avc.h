
#pragma once
#include <atomic>
#include <cstdint>
#include <cstring>

namespace idroid::avc {
inline constexpr unsigned kAvc = 1, kHevc = 2;

constexpr bool admitted(uint8_t reply, unsigned codec) {
  return (reply & ~(kAvc | kHevc)) == 0x80 && (reply & codec);
}
inline unsigned requested = 0;
inline std::atomic<unsigned> registered{0};
inline std::atomic<int> mac_reg_state{0};
inline constexpr char kService[] = "/usr/libexec/videocodecd";
inline constexpr char kMacWebKitGpuSuffix[] =
    "/WebKit.framework/Versions/A/XPCServices/com.apple.WebKit.GPU.xpc/Contents/MacOS/com.apple.WebKit.GPU";
inline constexpr char kDevice[] = "/dev/idroid-avc";
inline constexpr char kHevcDevice[] = "/dev/idroid-hevc";

inline bool is_mac_service(const char* exe) {
  if (!exe) return false;
  const size_t n = strlen(exe), s = sizeof(kMacWebKitGpuSuffix) - 1;
  return n >= s && !strcmp(exe + n - s, kMacWebKitGpuSuffix);
}

inline bool is_service(const char* exe) {
  return exe && (!strcmp(exe, kService) || is_mac_service(exe));
}

struct Target {
  bool mac;
  uint64_t cache_fingerprint;
  uintptr_t registration;
  uintptr_t resolve;
  uintptr_t factory;
  uintptr_t hevc_factory;
  uintptr_t create_session;
};




inline constexpr Target kTargets[] = {
    {false, 0x8f9fb4f80a791a26ull, 0x18e93db08, 0x18046058c, 0x245fc5234, 0x246181c98, 0},
    {true, 0x26908b8edcb12448ull, 0x196e24f9c, 0x180461bcc, 0, 0, 0x196c23444},
};


inline Target active{};


int create(unsigned codec, void* allocator, void** decoder);
int create_hevc(unsigned codec, void* allocator, void** decoder);

int mac_create_session(void* a0, void* a1, void* a2, void* a3, void* a4, void* a5, void* a6);
}
