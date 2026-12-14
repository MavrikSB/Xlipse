// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstdint>

namespace idroid::commpage {
void install();
inline constexpr uint64_t kTimebaseNumer = 125, kTimebaseDenom = 3;
inline constexpr uint64_t kFrequency = 24000000;
uint64_t frequency();
uint64_t absolute_time();
void update_fast_time(bool allow);
void quiescent_tick();
uint64_t host_frequency();
uint64_t reported_frequency();
}
