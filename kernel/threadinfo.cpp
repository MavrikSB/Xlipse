// SPDX-License-Identifier: GPL-3.0-or-later

#include "threadinfo.h"

#include <cstring>

namespace idroid::threadinfo {
namespace {

void put32(uint8_t* out, size_t at, int32_t value) {
  std::memcpy(out + at, &value, sizeof value);
}

void put64(uint8_t* out, size_t at, uint64_t value) {
  std::memcpy(out + at, &value, sizeof value);
}

}  // namespace

// struct proc_threadinfo (bsd/sys/proc_info.h):
//   uint64_t pth_user_time, pth_system_time;              // 0, 8
//   int32_t  pth_cpu_usage, pth_policy, pth_run_state,    // 16, 20, 24, 28
//            pth_flags, pth_sleep_time, pth_curpri,       // 32, 36
//            pth_priority, pth_maxpriority;               // 40, 44
//   char     pth_name[MAXTHREADNAMESIZE];                 // 48, 64 bytes
void fill(uint8_t* out, const Facts& facts) {
  std::memset(out, 0, kProcThreadInfoSize);
  put64(out, 0, facts.user_time);
  put64(out, 8, facts.system_time);
  put32(out, 16, facts.cpu_usage);
  put32(out, 20, facts.policy);
  put32(out, 24, facts.run_state);
  put32(out, 28, facts.flags);
  put32(out, 32, facts.sleep_time);
  put32(out, 36, facts.curpri);
  put32(out, 40, facts.priority);
  put32(out, 44, facts.maxpriority);
  if (facts.name) {
    size_t n = std::strlen(facts.name);
    if (n > 63) n = 63;  // MAXTHREADNAMESIZE - 1, and the record keeps its NUL
    std::memcpy(out + 48, facts.name, n);
  }
}

size_t ids_fit(size_t cap, size_t count) {
  size_t fit = cap / sizeof(uint64_t);
  return fit > count ? count : fit;
}

}  // namespace idroid::threadinfo
