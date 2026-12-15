// SPDX-License-Identifier: GPL-3.0-or-later

// The records proc_info's thread queries answer with, packed as XNU's
// bsd/sys/proc_info.h lays them out. Kept apart from proc_info so a host test
// reads the layout without the kernel around it.
#pragma once

#include <cstddef>
#include <cstdint>

namespace idroid::threadinfo {

// struct proc_threadinfo, MAXTHREADNAMESIZE 64.
constexpr size_t kProcThreadInfoSize = 112;

// One thread's facts, as Linux's /proc gives them. Times are in the same
// absolute-time units task_info reports.
struct Facts {
  uint64_t user_time = 0;
  uint64_t system_time = 0;
  int32_t cpu_usage = 0;   // scaled percentage; /proc has no XNU equivalent
  int32_t policy = 0;     // XNU POLICY_TIMESHARE is 1
  int32_t run_state = 0;  // TH_STATE_*
  int32_t flags = 0;
  int32_t sleep_time = 0;
  int32_t curpri = 0;
  int32_t priority = 0;
  int32_t maxpriority = 0;
  const char* name = nullptr;
};

// Writes one struct proc_threadinfo (kProcThreadInfoSize bytes) into `out`.
void fill(uint8_t* out, const Facts& facts);

// How many thread ids, eight bytes each, fit in `cap` bytes: what a caller's
// buffer holds of a list of `count`.
size_t ids_fit(size_t cap, size_t count);

}  // namespace idroid::threadinfo
