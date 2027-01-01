// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <fcntl.h>
#include <cstdint>
#include <initializer_list>
#include <ucontext.h>

#include "qos_nice.h"
#include "trap.h"

namespace idroid::threads {

struct GuestRegs {
  uint64_t x[8];
  uint64_t sp, pc, x18;
};

struct Registration {
  uint64_t thread_start, wqthread, pthread_size;
  uint64_t dispatchqueue_offset;
  uint32_t tsd_offset;
  uint32_t mach_thread_self_offset;
};
extern Registration g_reg;

struct GuestState {
  uint64_t x[29];
  uint64_t fp, lr, sp, pc;
  uint32_t cpsr, flags;
};
static_assert(sizeof(GuestState) == 68 * 4, "ARM_THREAD_STATE64_COUNT words");

int spawn(const GuestRegs& r, uint32_t thread_port, bool suspended = false,
          uint32_t initial_policy_state = 0);
int spawn_state(const GuestState& st, uint32_t thread_port);

trap::Sys bsdthread_create(trap::Ctx& c, const uint64_t* a);
trap::Sys bsdthread_terminate(trap::Ctx& c, const uint64_t* a);
trap::Sys workq_kernreturn(trap::Ctx& c, const uint64_t* a);

void reset_after_fork();
void kill_others();
void registered();

constexpr uint32_t kWorkerSigmask = [] {
  uint32_t open = 0;
  for (int dsig : {4, 5, 7, 8, 9, 10, 11, 12, 13, 17, 27}) open |= 1u << (dsig - 1);
  return ~open & 0x7fffffffu;
}();
int allow_worker_signals(uint32_t mask);

extern bool g_qos_nice;
void qos_nice_init();
void qos_nice_reset_self(uint32_t initial_qos = 0);
void qos_nice_apply_again();
void qos_nice_apply(uint32_t qos);
void qos_nice_background(bool background);
inline void (*g_nice_reset_new_thread)() = nullptr;
void qos_nice_set_self(qos_nice::SetSelfAction act);
bool qos_nice_apply_policy(uint32_t port, qos_nice::PolicyAction act);

void kevent_request(bool manager);
void workloop_request(uint64_t id, int32_t qos);

inline thread_local bool t_constrained_worker = false;
inline void (*g_blocking_enter)(bool*) = nullptr;
inline void (*g_blocking_leave)(bool) = nullptr;

inline bool fd_may_block(int fd) {
  if (__builtin_expect(!t_constrained_worker || g_blocking_enter == nullptr, 1)) return false;
  const int fl = fcntl(fd, F_GETFL);
  return fl >= 0 && !(fl & O_NONBLOCK);
}

struct BlockingGuard {
  bool active = false;
  explicit BlockingGuard(bool may_block = true) {
    if (__builtin_expect(may_block && t_constrained_worker && g_blocking_enter != nullptr, 0))
      g_blocking_enter(&active);
  }
  ~BlockingGuard() {
    if (__builtin_expect(active && g_blocking_leave != nullptr, 0))
      g_blocking_leave(active);
  }
  BlockingGuard(const BlockingGuard&) = delete;
  BlockingGuard& operator=(const BlockingGuard&) = delete;
};

extern int g_max_active_constrained_override;
extern int g_fail_worker_create_count;
int active_constrained_count();
int worker_count();

}
