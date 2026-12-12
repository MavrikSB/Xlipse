// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstdint>
#include <pthread.h>
#include <ucontext.h>

namespace idroid {

struct ThreadHost {
  static constexpr uint64_t kMagic = 0x524f4944;
  static constexpr uint64_t kStackSize = 0x40000;
  static constexpr uint64_t kAltStackOffset = 0x2000;
  uint64_t magic;
  uint64_t host_x18;
  uint64_t tsd;
  uint32_t thread_port;
  uint32_t reply_port;
  uint64_t guest_tid;
  int32_t host_tid;
  int32_t in_handler;
  uint64_t host_tpidr;
  ucontext_t* in_call;
  uint64_t tmp_x15;
  uint64_t tmp_x16;
  alignas(16) uint64_t fast_q[64];
  alignas(16) ucontext_t fast_uc;
  int32_t suspend_count;
  int32_t stopped;
  ucontext_t* stopped_uc;
  int32_t call_state;
};
static_assert(__builtin_offsetof(ThreadHost, host_x18) == 8);
static_assert(__builtin_offsetof(ThreadHost, host_tpidr) == 48);
static_assert(__builtin_offsetof(ThreadHost, tmp_x15) == 64);
static_assert(__builtin_offsetof(ThreadHost, tmp_x16) == 72);
static_assert(__builtin_offsetof(ThreadHost, fast_q) == 80);
static_assert(__builtin_offsetof(ThreadHost, fast_uc) == 592);
static_assert(__builtin_offsetof(ucontext_t, uc_mcontext) == 176);
static_assert(__builtin_offsetof(mcontext_t, regs) == 8);
static_assert(__builtin_offsetof(mcontext_t, sp) == 256);
static_assert(__builtin_offsetof(mcontext_t, pc) == 264);
static_assert(__builtin_offsetof(mcontext_t, pstate) == 272);
static_assert(sizeof(ThreadHost) <= ThreadHost::kAltStackOffset);

ThreadHost* thread_prepare();
void thread_retire();
void threads_retired_reset();
ThreadHost* current_thread();

inline constexpr int kDumpSignal = 30;

inline constexpr int kSuspendSignal = 63;
int thread_suspend_port(uint32_t port);
int thread_resume_port(uint32_t port);
int thread_get_state_port(uint32_t port, uint32_t flavor, uint32_t* out, uint32_t* count);
void stop_if_suspended(ThreadHost* th, ucontext_t* uc);

int create_host_thread(pthread_t* t, const pthread_attr_t* attr, void* (*main)(void*), void* arg);

void install_signal_handlers();
void log_guest_frames(uint64_t fp);
void log_crash_messages();
void probe_add(uint64_t addr, int hits, int reg = -1, int64_t off = 0, int64_t off2 = INT64_MIN);
void probes_arm();
void poke_add(uint64_t addr, uint32_t insn);
void probes_enable(bool on);
extern uint32_t g_probe_after;
void probe_tick();
void install_seccomp();

}

extern "C" void idroid_enter_guest_regs(const uint64_t* regs) __attribute__((noreturn));
extern "C" void idroid_fast_svc_entry();
extern "C" int idroid_guest_cas32(uint32_t* addr, uint32_t* expected, uint32_t desired);
extern "C" char idroid_guest_cas32_fault_lo[];
extern "C" char idroid_guest_cas32_fault_hi[];
extern "C" char idroid_guest_cas32_recover[];
