// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <fcntl.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>

namespace idroid::backlight {

struct Level {
  uint32_t milli_nits;
  uint32_t brightness;
  bool operator==(const Level&) const = default;
};

inline bool level_of(double nits, double brightness, Level* out) {
  if (!(nits >= 0.001 && nits <= 100000) || !(brightness >= 0 && brightness <= 1)) return false;
  *out = {static_cast<uint32_t>(nits * 1000), static_cast<uint32_t>(brightness * 65536)};
  return true;
}

inline bool keep(const char* path, const Level& level) {
  const int fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
  if (fd < 0) return false;
  const bool whole = pwrite(fd, &level, sizeof level, 0) == static_cast<ssize_t>(sizeof level);
  close(fd);
  return whole;
}

class Keeper {
 public:
  bool keep(const char* path, const Level& level) {
    uint64_t both = static_cast<uint64_t>(level.milli_nits) << 32 | level.brightness;
    if (last_.exchange(both, std::memory_order_relaxed) == both) return true;
    if (backlight::keep(path, level)) return true;
    last_.compare_exchange_strong(both, 0, std::memory_order_relaxed);
    return false;
  }

 private:
  std::atomic<uint64_t> last_{0};
};

inline bool kept(const char* path, Level* out) {
  const int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0) return false;
  Level level;
  const bool whole = pread(fd, &level, sizeof level, 0) == static_cast<ssize_t>(sizeof level);
  close(fd);
  if (!whole || !level.milli_nits || level.brightness > 65536) return false;
  *out = level;
  return true;
}

}
