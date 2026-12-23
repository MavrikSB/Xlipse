// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once



#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "darwin.h"

namespace idroid::trap::event_detail {




inline constexpr size_t kEventMax = 64, kPayloadMax = 96;






template <typename CopyIn>
int read_string(uint64_t addr, char* out, size_t cap, CopyIn&& copy_in) {
  namespace d = idroid::darwin;
  if (!addr) return d::EFAULT_;
  size_t len = 0;
  while (len < cap) {
    size_t n = std::min<size_t>(cap - len, 4096 - ((addr + len) & 4095));
    if (!copy_in(out + len, addr + len, n)) return d::EFAULT_;
    if (void* nul = std::memchr(out + len, 0, n)) {
      len = static_cast<size_t>(static_cast<char*>(nul) - out);
      out[len] = 0;
      return 0;
    }
    len += n;
  }
  return d::ENAMETOOLONG_;
}

}
