// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cerrno>
#include <cstdint>
#include <sched.h>

namespace idroid::pthread_cancel {

inline constexpr uint32_t kNotCancelPt = 0x00000004u;
inline constexpr uint32_t kCancel = 0x00000008u;
inline constexpr uint32_t kCanceled = 0x00000010u;
inline constexpr uint32_t kCancelDisable = 0x00000020u;
inline constexpr uint32_t kWakeSent = 0x00000040u;
inline constexpr uint32_t kWakeInFlightUnit = 0x00000100u;
inline constexpr uint32_t kWakeInFlightMask = 0xffffff00u;
static_assert((kNotCancelPt | kCancel | kCanceled | kCancelDisable) == 0x3cu && kCancel == 0x08u);
static_assert((kWakeSent & 0x3cu) == 0 && (kWakeInFlightMask & 0x7fu) == 0);

inline constexpr int32_t kActionCheck = 0;
inline constexpr int32_t kActionEnable = 1;
inline constexpr int32_t kActionDisable = 2;

inline constexpr uint32_t kUlfWaitCancelPoint = 0x00020000u;

inline constexpr uint32_t kInitialFlags = kNotCancelPt;

inline long (*g_cancel_syscall)(const uint32_t* cancel_flags, long num,
                                long a0, long a1, long a2, long a3, long a4, long a5) = nullptr;
inline void (*g_wait_cancel_wake)(uint32_t* cancel_flags, uint32_t expected) = nullptr;
inline void (*g_notify_cancel_wake)(uint32_t* cancel_flags) = nullptr;
inline void (*g_drain_cancel_signal)() = nullptr;

inline thread_local const uint32_t* t_active_cancel_flags = nullptr;

inline bool should_cancel(uint32_t flags) {
  return (flags & (kCancelDisable | kCancel | kCanceled)) == kCancel;
}

inline bool should_cancel_atomic(const uint32_t* flags) {
  return flags && should_cancel(__atomic_load_n(flags, __ATOMIC_ACQUIRE));
}

inline bool should_cancel_active(const uint32_t* flags) {
  if (!flags) return false;
  const uint32_t v = __atomic_load_n(flags, __ATOMIC_SEQ_CST);
  return (v & (kNotCancelPt | kCancelDisable | kCancel | kCanceled)) == kCancel;
}

inline bool mark_cancel(uint32_t* flags) {
  if (!flags) return false;
  uint32_t cur = __atomic_load_n(flags, __ATOMIC_ACQUIRE);
  for (;;) {
    if (cur & kCanceled) return false;
    const bool will_wake = (cur & (kNotCancelPt | kCancelDisable)) == 0;
    if ((cur & kCancel) && !will_wake) return false;
    uint32_t next = cur | kCancel;
    if (will_wake) {
      if ((cur & kWakeInFlightMask) == kWakeInFlightMask) continue;
      next = (next | kWakeSent) + kWakeInFlightUnit;
    }
    if (__atomic_compare_exchange_n(flags, &cur, next, false,
                                    __ATOMIC_SEQ_CST, __ATOMIC_ACQUIRE)) {
      return will_wake;
    }
  }
}

inline void finish_cancel_wake(uint32_t* flags) {
  if (!flags) return;
  const uint32_t prev = __atomic_fetch_sub(flags, kWakeInFlightUnit, __ATOMIC_SEQ_CST);
  const uint32_t after = prev - kWakeInFlightUnit;
  if ((after & kWakeInFlightMask) == 0 && (after & kNotCancelPt) != 0 &&
      g_notify_cancel_wake != nullptr) {
    g_notify_cancel_wake(flags);
  }
}

inline void quiesce_and_drain_wake(uint32_t* flags) {
  const int saved_errno = errno;
  uint32_t cur = __atomic_load_n(flags, __ATOMIC_ACQUIRE);
  while ((cur & kWakeInFlightMask) != 0) {
    if (g_wait_cancel_wake != nullptr) {
      g_wait_cancel_wake(flags, cur);
    } else {
      sched_yield();
    }
    cur = __atomic_load_n(flags, __ATOMIC_ACQUIRE);
  }
  if (g_drain_cancel_signal != nullptr) g_drain_cancel_signal();
  __atomic_fetch_and(flags, ~kWakeSent, __ATOMIC_RELEASE);
  errno = saved_errno;
}

inline bool canceled(uint32_t* flags, int32_t action) {
  if (!flags) return false;
  if (action == kActionEnable) {
    __atomic_fetch_and(flags, ~kCancelDisable, __ATOMIC_SEQ_CST);
    return true;
  }
  if (action == kActionDisable) {
    __atomic_fetch_or(flags, kCancelDisable, __ATOMIC_SEQ_CST);
    return true;
  }
  uint32_t cur = __atomic_load_n(flags, __ATOMIC_ACQUIRE);
  for (;;) {
    if (!should_cancel(cur)) return false;
    const uint32_t next = (cur & ~kCancel) | kCanceled;
    if (__atomic_compare_exchange_n(flags, &cur, next, false,
                                    __ATOMIC_SEQ_CST, __ATOMIC_ACQUIRE)) {
      return true;
    }
  }
}

struct CancelPointGuard {
  uint32_t* flags;
  const uint32_t* prev_active;
  bool pending;

  explicit CancelPointGuard(uint32_t* f)
      : flags(f), prev_active(t_active_cancel_flags), pending(false) {
    if (flags) {
      const uint32_t prev = __atomic_fetch_and(flags, ~kNotCancelPt, __ATOMIC_SEQ_CST);
      pending = should_cancel(prev);
      t_active_cancel_flags = flags;
    }
  }
  ~CancelPointGuard() {
    t_active_cancel_flags = prev_active;
    if (!flags || prev_active != nullptr) return;
    const uint32_t prev = __atomic_fetch_or(flags, kNotCancelPt, __ATOMIC_SEQ_CST);
    if (__builtin_expect((prev & (kWakeInFlightMask | kWakeSent)) != 0, 0)) {
      quiesce_and_drain_wake(flags);
    }
  }
  bool should_cancel_now() const { return pending; }

  CancelPointGuard(const CancelPointGuard&) = delete;
  CancelPointGuard& operator=(const CancelPointGuard&) = delete;
};

inline bool use_cancel_syscall() {
  return __builtin_expect(t_active_cancel_flags != nullptr && g_cancel_syscall != nullptr, 0);
}

inline long raw_or_cancel(long num, long a0 = 0, long a1 = 0, long a2 = 0,
                          long a3 = 0, long a4 = 0, long a5 = 0) {
  const long r = g_cancel_syscall(t_active_cancel_flags, num, a0, a1, a2, a3, a4, a5);
  if (r < 0 && r > -4096) {
    errno = static_cast<int>(-r);
    return -1;
  }
  return r;
}

}
