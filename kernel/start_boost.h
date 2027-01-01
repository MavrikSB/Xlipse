// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <sched.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>

#include "commpage.h"
#include "cpu_topo.h"
#include "shm.h"

namespace idroid::start_boost {

constexpr int64_t kForkNs = 50 * 1000000LL;
constexpr int64_t kExecNs = 300 * 1000000LL;

struct SchedAttr {
  uint32_t size, policy;
  uint64_t flags;
  int32_t nice;
  uint32_t priority;
  uint64_t runtime, deadline, period;
  uint32_t util_min, util_max;
};

inline long sys_clamp(uint32_t util_min) {
  SchedAttr a{};
  a.size = sizeof a;
  a.flags = 0x08 | 0x10 | 0x20;
  a.util_min = util_min;
  return syscall(SYS_sched_setattr, 0, &a, 0);
}

inline long sys_clamped() {
  SchedAttr a{};
  return syscall(SYS_sched_getattr, 0, &a, sizeof a, 0) ? -1 : static_cast<long>(a.util_min);
}

inline uint32_t g_background_util = 256;

inline bool sys_capped(int32_t tid) {
  SchedAttr a{};
  return g_background_util && !syscall(SYS_sched_getattr, tid, &a, sizeof a, 0) && a.util_max == g_background_util;
}

inline void sys_set_background(int32_t tid, bool background) {
  if (!g_background_util || (!background && !sys_capped(tid))) return;
  SchedAttr a{};
  a.size = sizeof a;
  a.flags = 0x08 | 0x10 | 0x40;
  a.util_max = background ? g_background_util : 1024;
  if (background) a.flags |= 0x20;
  if (syscall(SYS_sched_setattr, tid, &a, 0)) return;
  const auto& cpus = cpu_topo::g_info;
  if (cpus.heterogeneous) sched_setaffinity(tid, sizeof(cpu_set_t), background ? &cpus.e_mask : &cpus.all_mask);
}

inline int64_t sys_now() {
  uint64_t v;
  asm volatile("mrs %0, cntvct_el0" : "=r"(v));
  return static_cast<int64_t>(v);
}

inline int64_t sys_ticks(int64_t ns) {
  return static_cast<int64_t>(shm::ns_to_ticks(static_cast<uint64_t>(ns), commpage::host_frequency()));
}

inline long (*g_clamp)(uint32_t) = sys_clamp;
inline long (*g_clamped)() = sys_clamped;
inline bool (*g_capped)() = [] { return sys_capped(0); };
inline int64_t (*g_now)() = sys_now;
inline int64_t (*g_ticks)(int64_t) = sys_ticks;

constexpr uint32_t kFastest = 1024;
constexpr uint32_t kFast = 640;

inline std::atomic<bool> g_refused{false};
inline thread_local int64_t t_until = 0;
inline thread_local uint32_t t_level = 0;
inline thread_local uint32_t t_before = 0;

inline bool active() { return t_until != 0; }

inline bool still_ours() { return g_clamped() == static_cast<long>(t_level); }

inline void end() {
  if (!active()) return;
  if (still_ours()) g_clamp(t_before);
  t_until = 0;
}

inline void begin(int64_t ns, uint32_t level = kFastest) {
  if (g_refused.load(std::memory_order_relaxed)) return;
  if (active() && !still_ours()) t_until = 0;
  const long before = active() ? static_cast<long>(t_before) : g_clamped();
  if (before > static_cast<long>(level)) level = static_cast<uint32_t>(before);
  if (!active()) {
    if (before < 0 || g_clamp(level) != 0) {
      if (before >= 0 && g_capped()) return;
      g_refused.store(true, std::memory_order_relaxed);
      return;
    }
    t_before = static_cast<uint32_t>(before);
    t_level = level;
  } else if (level != t_level && g_clamp(level) == 0) {
    t_level = level;
  }
  const int64_t until = g_now() + g_ticks(ns);
  if (until > t_until) t_until = until;
}

inline void tick() {
  if (active() && g_now() >= t_until) end();
}

inline thread_local uint32_t t_traps = 0;
inline void on_trap() {
  if (__builtin_expect(active(), 0) && !(++t_traps % 4)) tick();
}

class ThreadGuard {
 public:
  ThreadGuard() : dropped_(active() && still_ours()) {
    if (dropped_) g_clamp(t_before);
    else t_until = 0;
  }
  ~ThreadGuard() {
    if (dropped_ && (g_clamped() != static_cast<long>(t_before) || g_clamp(t_level) != 0)) t_until = 0;
  }
  ThreadGuard(const ThreadGuard&) = delete;
  ThreadGuard& operator=(const ThreadGuard&) = delete;

 private:
  const bool dropped_;
};

}
