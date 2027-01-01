// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace idroid::trap {
struct NetworkRoute {
  static constexpr uint32_t kDnsBridgeOnly = 0x80;
  uint32_t addr = 0, mask = 0, gateway = 0;
  uint32_t flags = 0;
  bool published = false;
  bool operator==(const NetworkRoute&) const = default;

  bool routed() const { return addr != 0; }
  bool expensive() const { return (flags & 0x60) == 0x60; }
  int32_t media(bool wifi_bridge) const {
    return wifi_bridge && functional_type() != 5 ? 0x80 : 0x20;
  }
  uint32_t functional_type() const {
    if (!(flags & 4)) return 0;
    switch (flags & (2 | 8 | 16)) {
      case 2: return 3;
      case 8: return 5;
      case 16: return 2;
      default: return 0;
    }
  }
};
NetworkRoute network_route();
}
