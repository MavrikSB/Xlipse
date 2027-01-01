// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstdint>

namespace idroid::wifi {

enum class Band : uint8_t { kNone, k2GHz, k5GHz, k6GHz };

struct Channel {
  Band band = Band::kNone;
  uint32_t number = 0;
};

inline Channel channel_of(uint32_t freq) {
  if (freq == 2484) return {Band::k2GHz, 14};
  if (freq >= 2412 && freq <= 2472) return {Band::k2GHz, (freq - 2407) / 5};
  if (freq >= 5180 && freq <= 5885) return {Band::k5GHz, (freq - 5000) / 5};
  if (freq >= 5955 && freq <= 7115) return {Band::k6GHz, (freq - 5950) / 5};
  return {};
}

inline bool band_reported_to_guest(Band band) {
  return band == Band::k2GHz || band == Band::k5GHz;
}

inline bool scan_batch_ends_enumeration(bool using_table, bool deferred_pending, uint32_t offered) {
  return (!using_table || deferred_pending) && offered > 0;
}

}
