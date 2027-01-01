// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <atomic>
#include <cstdint>
#include <poll.h>
#include <pthread.h>
#include <ucontext.h>

namespace idroid {

struct DarwinSigInfo {
  int32_t signo;
  int32_t err;
  int32_t code;
  int32_t pid;
  uint32_t uid;
  int32_t status;
  uint64_t addr;
  uint64_t value;
  int64_t band;
  uint64_t pad[7];
};
static_assert(sizeof(DarwinSigInfo) == 104);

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
  uint32_t pending_sigs;
  uint32_t guest_sigmask;
  int32_t suspend_count;
  uint32_t traps;
  alignas(16) uint64_t fast_q[64];
  alignas(16) ucontext_t fast_uc;
  int32_t stopped;
  ucontext_t* stopped_uc;
  int32_t call_state;
  uint32_t sigsuspend_restore_mask;
  uint32_t sigsuspend_temp_mask;
  uint8_t has_sigsuspend_restore;
  uint8_t on_altstack;
  uint8_t _sig_pad[2];
  uint64_t altstack_sp;
  uint64_t altstack_size;
  int32_t altstack_flags;
  uint8_t can_restart;
  uint8_t _altstack_pad[3];
  uint64_t restart_pc;
  uint64_t restart_x0;
  uint64_t restart_x16;
  uint64_t restart_pstate;
  uint64_t thread_port_key;
  uint32_t fast_fpsr;
  uint32_t fast_fpcr;
  int32_t terminating;
  int32_t pthread_made;
  std::atomic<uint32_t>* location_wait;
  uint32_t qos_policy_state;
  int32_t nice_delta;
  int32_t nice_lock;
  uint64_t cpu_register;
  int32_t startup_lock;
  int32_t unstarted;
  uint32_t cancel_flags;
  int32_t suspend_holds;
};
static_assert(__builtin_offsetof(ThreadHost, host_x18) == 8);
static_assert(__builtin_offsetof(ThreadHost, host_tpidr) == 48);
static_assert(__builtin_offsetof(ThreadHost, tmp_x15) == 64);
static_assert(__builtin_offsetof(ThreadHost, tmp_x16) == 72);
static_assert(__builtin_offsetof(ThreadHost, pending_sigs) == 80);
static_assert(__builtin_offsetof(ThreadHost, guest_sigmask) == 84);
static_assert(__builtin_offsetof(ThreadHost, suspend_count) == 88);
static_assert(__builtin_offsetof(ThreadHost, fast_q) == 96);
static_assert(__builtin_offsetof(ThreadHost, fast_uc) == 608);
static_assert(__builtin_offsetof(ThreadHost, fast_fpsr) == 5264);
static_assert(__builtin_offsetof(ucontext_t, uc_mcontext) == 176);
static_assert(__builtin_offsetof(mcontext_t, regs) == 8);
static_assert(__builtin_offsetof(mcontext_t, sp) == 256);
static_assert(__builtin_offsetof(mcontext_t, pc) == 264);
static_assert(__builtin_offsetof(mcontext_t, pstate) == 272);
static_assert(sizeof(ThreadHost) <= ThreadHost::kAltStackOffset);

ThreadHost* thread_prepare();
bool thread_registered(const ThreadHost* th);
struct LiveThread {
  uint32_t port;
  uint64_t key;
};
uint32_t live_threads(LiveThread* out, uint32_t max);
bool live_thread_named(uint32_t port);
void thread_retire();
void threads_retired_reset();
ThreadHost* current_thread();
ThreadHost* self_thread();
bool thread_with_port(uint32_t port, void (*fn)(ThreadHost* th, void* ctx), void* ctx);
bool thread_with_port_key(uint32_t port, void (*fn)(ThreadHost* th, uint64_t key, void* ctx), void* ctx);
void each_live_thread(void (*fn)(ThreadHost* th));
void thread_mark_started(ThreadHost* th);
void thread_startup_enter(ThreadHost* th);
void thread_startup_leave(ThreadHost* th);

inline constexpr int kDumpSignal = 30;

inline constexpr int kSuspendSignal = 63;
inline constexpr int kTerminateSignal = 62;
inline constexpr int kCancelSignal = 61;
int thread_suspend_port(uint32_t port);
int thread_resume_port(uint32_t port);
bool thread_markcancel_port(uint32_t port);
int thread_terminate_port(uint32_t port);
bool thread_ending();
void end_if_terminating();
bool stop_exec_siblings();
int thread_get_state_port(uint32_t port, uint32_t flavor, uint32_t* out, uint32_t* count);
int thread_info_port(uint32_t port, int32_t flavor, uint32_t* out, uint32_t* count);
void set_dispatchqueue_offset(uint64_t off);
bool try_heal_zero_x18_tsd_fault(ucontext_t* uc, uint64_t faddr, uint64_t tsd);
bool is_guest_null_pc_fault(int sig, int si_code, uint64_t pc, uint64_t fault_addr,
                            const ThreadHost* th, uint64_t sp, uint64_t lr, bool from_guest);
void stop_if_suspended(ThreadHost* th, ucontext_t* uc);

struct TaskHold {
  int32_t held;
  std::atomic<uint32_t> seq;
};
extern "C" {
inline TaskHold* g_task_hold = nullptr;
}
static_assert(__builtin_offsetof(TaskHold, held) == 0, "entry.S reads held at 0");
inline bool task_held() {
  return g_task_hold && __atomic_load_n(&g_task_hold->held, __ATOMIC_ACQUIRE) != 0;
}
void wait_task_hold();

int guest_sigaction(int dsig, uint64_t nsa_addr, uint64_t osa_addr);
int guest_sigprocmask(ThreadHost* th, int how, uint64_t set_addr, uint64_t oset_addr);
int guest_sigsuspend(ThreadHost* th, uint32_t dmask);
int guest_sigwait(ThreadHost* th, uint64_t set_addr, uint64_t sig_addr, bool cancelable = false);
int guest_masked_poll(ThreadHost* th, uint32_t dmask, pollfd* fds, nfds_t count, int timeout);
bool guest_cancelable_sleep(ThreadHost* th, const struct timespec* ts);
int guest_cancelable_poll(ThreadHost* th, pollfd* fds, nfds_t count, int timeout);
int guest_sigaltstack(ThreadHost* th, uint64_t nss_addr, uint64_t oss_addr);
bool guest_sigreturn(ThreadHost* th, ucontext_t* uc, uint64_t uctx_addr, int infostyle, int* err_out);
bool guest_signal_is_caught(int dsig);
bool guest_signal_for_host(int dsig);
bool guest_signal_has_pending(ThreadHost* th);
uint32_t guest_sigpending(ThreadHost* th);
bool guest_sigchld_autoreap();
void guest_signals_set_mask(ThreadHost* th, uint32_t dmask);
void guest_signals_reset_default(uint32_t dmask);
void guest_signals_on_fork(ThreadHost* th);
void guest_signals_on_exec(ThreadHost* th);

int create_host_thread(pthread_t* t, const pthread_attr_t* attr, void* (*main)(void*), void* arg);
int create_guest_thread(pthread_t* t, const pthread_attr_t* attr, void* (*main)(void*), void* arg);

void install_signal_handlers();
void log_guest_frames(uint64_t fp);
void log_crash_messages();
void probe_add(uint64_t addr, int hits, int reg = -1, int64_t off = 0, int64_t off2 = INT64_MIN);
void probes_arm();
void probes_before_fork();
void probes_after_fork();
void poke_add(uint64_t addr, uint32_t insn);
void probes_enable(bool on);
bool probes_configured();
extern uint32_t g_probe_after;
void probe_tick();
void install_seccomp();

}

extern "C" void idroid_enter_guest_regs(const uint64_t* regs) __attribute__((noreturn));
extern "C" void idroid_enter_guest_state(const uint64_t* state) __attribute__((noreturn));
extern "C" void idroid_fast_svc_entry();
extern "C" int idroid_guest_store32(void* addr, uint32_t value);
extern "C" int idroid_guest_write(void* dst, const void* src, size_t n);
extern "C" int idroid_guest_cas32(uint32_t* addr, uint32_t* expected, uint32_t desired);
extern "C" int idroid_guest_load_acq(const void* addr, uint64_t* out, unsigned size);
extern "C" int idroid_guest_store_rel(void* addr, uint64_t val, unsigned size);
extern "C" int idroid_guest_cas(void* addr, uint64_t* expected, uint64_t desired, unsigned size);
extern "C" int idroid_guest_cas_pair(void* addr, uint64_t* expected, const uint64_t* desired, unsigned size);
extern "C" char idroid_guest_word_fault_lo[];
extern "C" char idroid_guest_word_fault_hi[];
extern "C" char idroid_guest_word_recover[];
extern "C" long idroid_cancel_syscall(const uint32_t* cancel_flags, long num,
                                      long a0, long a1, long a2, long a3, long a4, long a5);
extern "C" char idroid_cancel_syscall_lo[];
extern "C" char idroid_cancel_syscall_hi[];
extern "C" char idroid_cancel_syscall_eintr[];
