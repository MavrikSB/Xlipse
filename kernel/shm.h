// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <sys/types.h>

#include <cstddef>
#include <cstdint>

#include <atomic>

namespace idroid::shm {

void init();

void* alloc(size_t size);
void* alloc_raw(size_t size);
void free(void* p);
void zero(void* p, size_t len);
template <typename T>
T* make(size_t count = 1) { return static_cast<T*>(alloc(sizeof(T) * count)); }

class Lock {
 public:
  void lock();
  void unlock();

  std::atomic<uint64_t> s_{0};
};

struct Hold {
  explicit Hold(Lock& l) : l_(l) { l_.lock(); }
  ~Hold() { l_.unlock(); }
  Hold(const Hold&) = delete;
  Hold& operator=(const Hold&) = delete;
  Lock& l_;
};

int continue_process(pid_t pid);

void quiesce_others();

void wait_for_signal();
void reset_after_fork();
void clear_tid_cache();
int tid();

struct QuiesceGuard {
  QuiesceGuard();
  ~QuiesceGuard();
  QuiesceGuard(const QuiesceGuard&) = delete;
  QuiesceGuard& operator=(const QuiesceGuard&) = delete;
};

void wake_all(std::atomic<uint32_t>* word);
void futex_wake_one(std::atomic<uint32_t>* word);
void futex_wake_all(std::atomic<uint32_t>* word);
bool wait(std::atomic<uint32_t>* word, uint32_t expect, int64_t timeout_ns,
          bool* interrupted = nullptr);
bool wait_raw(std::atomic<uint32_t>* word, uint32_t expect, int64_t timeout_ns,
              bool* interrupted = nullptr);

extern uint32_t g_spin_cap_us;
constexpr uint32_t kPhoneSpinCapUs = 50;

struct SpinBudget {
  static constexpr uint16_t kWatchMin = 8;
  static constexpr uint8_t kMaxBackoff = 6;
  uint16_t found = kWatchMin;
  uint8_t skip = 0, backoff = 0;
  bool watch();
  void watched(bool hit);
};

inline thread_local std::atomic<uint32_t> t_signals{0};

enum class SpinSite : uint32_t { kMachRcv = 1, kWorker = 2 };

constexpr uint64_t ns_to_ticks(uint64_t ns, uint64_t freq) {
  const __uint128_t t = (static_cast<__uint128_t>(ns) * freq + 999999999) / 1000000000;
  return t > UINT64_MAX ? UINT64_MAX : static_cast<uint64_t>(t);
}
constexpr uint64_t ticks_to_ns(uint64_t ticks, uint64_t freq) {
  if (!freq) return 0;
  const __uint128_t ns = static_cast<__uint128_t>(ticks) * 1000000000 / freq;
  return ns > UINT64_MAX ? UINT64_MAX : static_cast<uint64_t>(ns);
}

bool spin_for_change(SpinSite site, uint32_t key, std::atomic<uint32_t>* word, uint32_t expect,
                     int64_t* timeout_ns, const std::atomic<uint32_t>* last = nullptr, uint32_t mine = 0);

}
