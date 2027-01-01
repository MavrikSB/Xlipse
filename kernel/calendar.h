// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <time.h>

#include <cstdint>

namespace idroid::calendar {

inline constexpr int kChange = 0;
inline constexpr int kSet = 1;
inline constexpr int kTypes = 2;
inline constexpr uint32_t kReplyId = 950;

template <class Now>
int64_t boot_time(Now now) {
  for (int tries = 0;; ++tries) {
    const int64_t before = now(CLOCK_BOOTTIME), day = now(CLOCK_REALTIME), after = now(CLOCK_BOOTTIME);
    if (after - before < 1'000'000 || tries == 20) return day - (before + (after - before) / 2);
  }
}

void watch();

}
