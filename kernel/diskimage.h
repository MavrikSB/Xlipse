// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace idroid::diskimage {

inline constexpr size_t kMountPointMax = 256;
inline constexpr size_t kSourceMax = 128;

inline constexpr char kAttachPrefix[] = ".idroid-attach-";
inline constexpr char kDetachPrefix[] = ".idroid-detach-";

inline constexpr char kMarkAttr[] = "user.idroid.volume";
inline constexpr size_t kTokenBytes = 16;

inline bool in_hidden_folder(const char* guest) {
  if (strncmp(guest, "/Volumes/", 9) != 0) return false;
  return strncmp(guest + 9, kAttachPrefix, sizeof kAttachPrefix - 1) == 0 ||
         strncmp(guest + 9, kDetachPrefix, sizeof kDetachPrefix - 1) == 0;
}

inline void mount_source(const char* name, char* out, size_t cap) {
  size_t n = 0;
  auto put = [&](const char* s, size_t len) {
    if (n + len >= cap) return false;
    memcpy(out + n, s, len);
    n += len;
    return true;
  };
  auto char_len = [](const unsigned char* p) -> size_t {
    unsigned char c = p[0];
    size_t len = c >= 0xc2 && c <= 0xdf ? 2 : c >= 0xe0 && c <= 0xef ? 3 : c >= 0xf0 && c <= 0xf4 ? 4 : 0;
    if (!len) return 0;
    unsigned char lo = c == 0xe0 ? 0xa0 : c == 0xf0 ? 0x90 : 0x80;
    unsigned char hi = c == 0xed ? 0x9f : c == 0xf4 ? 0x8f : 0xbf;
    if (p[1] < lo || p[1] > hi) return 0;
    for (size_t i = 2; i < len; ++i)
      if (p[i] < 0x80 || p[i] > 0xbf) return 0;
    return len;
  };
  if (cap == 0) return;
  if (put("idroid-dmg:", 11)) {
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(name); *p;) {
      unsigned char c = *p;
      if (size_t len = c >= 0x80 ? char_len(p) : 0) {
        if (!put(reinterpret_cast<const char*>(p), len)) break;
        p += len;
        continue;
      }
      bool plain = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '.' ||
                   c == '_' || c == '-';
      static const char kHex[] = "0123456789ABCDEF";
      const char esc[3] = {'%', kHex[c >> 4], kHex[c & 15]};
      if (!(plain ? put(reinterpret_cast<const char*>(p), 1) : put(esc, 3))) break;
      ++p;
    }
  }
  out[n] = 0;
}

extern const char* g_fwprep;

int attach(const char* image, const char* mount_point, bool browse, char* on, size_t on_cap, char* error,
           size_t error_cap);

int detach(const char* on, bool force, uint64_t generation = 0);

struct ExecRequest {
  const char *verb = nullptr, *target = nullptr, *mount_point = nullptr, *mount_root = nullptr;
  bool attaching = false, plist = false, quiet = false, browse = true, force = false, mount_random = false;
  uint64_t diskutil_generation = 0;
};
bool plan_exec(const char* path, const char* const* argv, ExecRequest& request);
char** run_exec(const ExecRequest& request);

void opening(const char* host_path, int linux_flags);

bool root_exec(const char* path, char* const* argv);

void boot();

}
