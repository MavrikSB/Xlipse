// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <errno.h>
#include <signal.h>
#include <time.h>

#include <cstdint>

namespace idroid::sigwait {

constexpr uint32_t bit(int dsig) { return 1u << (dsig - 1); }

inline constexpr uint32_t kNeverWaited = bit(9) | bit(17);
constexpr uint32_t waited(uint32_t set) { return set & ~kNeverWaited; }

constexpr bool ignores(int dsig, uint64_t handler, bool host_ignores) {
  if (dsig == 19 ) return false;
  if (handler == 1) return true;
  if (handler != 0) return false;
  return host_ignores || dsig == 16 || dsig == 20 || dsig == 23 || dsig == 28 || dsig == 29;
}

enum class From { kNone, kThread, kProcess, kHost };
struct Found {
  int dsig = 0;
  From from = From::kNone;
};

template <class LinuxOf>
Found lowest(uint32_t set, uint32_t thread_soft, uint32_t process_soft, const sigset_t& host,
             LinuxOf linux_of) {
  for (int dsig = 1; dsig <= 31; ++dsig) {
    if (!(set & bit(dsig))) continue;
    if (thread_soft & bit(dsig)) return {dsig, From::kThread};
    if (process_soft & bit(dsig)) return {dsig, From::kProcess};
    const int lsig = linux_of(dsig);
    if (lsig > 0 && sigismember(&host, lsig) == 1) return {dsig, From::kHost};
  }
  return {};
}

template <class Env>
int take(uint32_t set, uint32_t* thread_soft, uint32_t* process_soft, Env& env,
         int wake_lsig = 0) {
  auto linux_of = [&](int dsig) { return env.linux_of(dsig); };
  sigset_t waitable;
  sigemptyset(&waitable);
  for (int dsig = 1; dsig <= 31; ++dsig) {
    const int lsig = (set & bit(dsig)) ? linux_of(dsig) : 0;
    if (lsig > 0) sigaddset(&waitable, lsig);
  }
  if (wake_lsig > 0) sigaddset(&waitable, wake_lsig);
  for (;;) {
    if (env.interrupted()) return 0;
    sigset_t held;
    sigemptyset(&held);
    sigpending(&held);
    const Found f = lowest(set, thread_soft ? __atomic_load_n(thread_soft, __ATOMIC_ACQUIRE) : 0,
                           __atomic_load_n(process_soft, __ATOMIC_ACQUIRE), held, linux_of);
    int dsig = 0;
    if (f.from == From::kThread || f.from == From::kProcess) {
      uint32_t* soft = f.from == From::kThread ? thread_soft : process_soft;
      if (!(__atomic_fetch_and(soft, ~bit(f.dsig), __ATOMIC_ACQ_REL) & bit(f.dsig))) continue;
      dsig = f.dsig;
    } else {
      int lsig;
      if (f.from == From::kHost) {
        sigset_t one;
        sigemptyset(&one);
        sigaddset(&one, linux_of(f.dsig));
        const timespec now{0, 0};
        lsig = sigtimedwait(&one, nullptr, &now);
      } else {
        lsig = sigtimedwait(&waitable, nullptr, nullptr);
      }
      if (lsig <= 0) {
        if (errno != EAGAIN && errno != EINTR) return -errno;
        continue;
      }
      for (int d = 1; d <= 31 && !dsig; ++d)
        if ((set & bit(d)) && linux_of(d) == lsig) dsig = d;
      if (!dsig) continue;
      env.dequeued(dsig);
    }
    if (env.ignored(dsig)) continue;
    return dsig;
  }
}

}
