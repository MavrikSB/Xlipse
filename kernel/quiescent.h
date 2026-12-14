// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <atomic>
#include <cstdint>

namespace idroid::quiescent {

inline constexpr uint64_t kStepHz = 250;

using Pace = std::atomic<uint64_t>;

struct Claim {
  uint64_t counter;
  uint64_t pace;
};

inline bool claim(std::atomic<uint64_t>& counter, Pace& pace, uint64_t now, uint64_t frequency, Claim* c) {
  uint64_t last = pace.load(std::memory_order_acquire);
  const uint64_t wait = last & 1 ? frequency : frequency / kStepHz;
  if (static_cast<int64_t>(now - (last & ~1ull)) < static_cast<int64_t>(wait)) return false;
  *c = {counter.load(std::memory_order_relaxed), now | 1};
  return pace.compare_exchange_strong(last, c->pace, std::memory_order_acquire);
}

template <class Now>
void publish(std::atomic<uint64_t>& counter, Pace& pace, Claim c, Now now) {
  counter.compare_exchange_strong(c.counter, c.counter + 1, std::memory_order_seq_cst);
  pace.compare_exchange_strong(c.pace, now() & ~1ull, std::memory_order_release);
}

}
