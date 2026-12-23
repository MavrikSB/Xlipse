// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

namespace idroid::threadinfo {


constexpr size_t kProcThreadInfoSize = 112;



struct Facts {
  uint64_t user_time = 0;
  uint64_t system_time = 0;
  int32_t cpu_usage = 0;
  int32_t policy = 0;
  int32_t run_state = 0;
  int32_t flags = 0;
  int32_t sleep_time = 0;
  int32_t curpri = 0;
  int32_t priority = 0;
  int32_t maxpriority = 0;
  const char* name = nullptr;
};


void fill(uint8_t* out, const Facts& facts);



size_t ids_fit(size_t cap, size_t count);

}
