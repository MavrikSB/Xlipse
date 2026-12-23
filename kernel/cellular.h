// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstdint>

namespace idroid::cellular {

inline constexpr uint32_t kMagic = 0x4c434449;

struct Sim {
  uint8_t status;
  uint8_t bars;
  uint8_t type;
  char carrier[61];
};

struct Report {
  Sim sims[2];
};
static_assert(sizeof(Report) == 128);

void init();

void report(const Report& r);

bool wait(uint32_t seen, int timeout_ms, Report* out, uint32_t* generation);

}
