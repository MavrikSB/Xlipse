// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>

namespace idroid::trap {
struct NetworkLink {
  uint32_t flags = 0;
  constexpr bool routed() const { return flags & 1; }
  constexpr uint32_t index() const { return flags >> 8; }
  constexpr bool wifi() const { return (flags & 6) == 6; }
  constexpr uint32_t functional() const {
    if (!(flags & 4) || wifi()) return 3;
    if (flags & 8) return 5;
    if (flags & 16) return 2;
    return 0;
  }
};
uint32_t net_host_index(uint32_t guest);
uint32_t net_guest_index(uint32_t host_index);
uint32_t net_functional_type();
}
