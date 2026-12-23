// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once










#include <atomic>
#include <cstddef>
#include <cstdint>

#include "darwin.h"

namespace idroid::fsevents {


inline constexpr uint32_t kGetCurrentId = 0x40087367u;


inline constexpr size_t kIdBytes = 8;


inline constexpr uint64_t kNoEvent = 0;


inline constexpr int kUnwatched = -1;




inline constexpr size_t kMaxWatched = 64;



struct Watchers {
  std::atomic<int> fd[kMaxWatched];

  Watchers() {
    for (std::atomic<int>& f : fd) f.store(kUnwatched, std::memory_order_relaxed);
  }

  bool has(int f) const {
    if (f < 0) return false;
    for (const std::atomic<int>& e : fd)
      if (e.load(std::memory_order_relaxed) == f) return true;
    return false;
  }

  void note(int f) {
    if (f < 0) return;
    for (std::atomic<int>& e : fd) {
      int free = kUnwatched;
      if (e.compare_exchange_strong(free, f, std::memory_order_relaxed)) return;
    }
  }

  void forget(int f) {
    for (std::atomic<int>& e : fd) {
      int held = f;
      e.compare_exchange_strong(held, kUnwatched, std::memory_order_relaxed);
    }
  }
};

inline Watchers& watchers() {
  static Watchers w;
  return w;
}



inline void note(int fd) { watchers().note(fd); }
inline void forget(int fd) { watchers().forget(fd); }
inline bool watched(int fd) { return watchers().has(fd); }



inline void fd_duplicated(int from, int to) {
  forget(to);
  if (watched(from)) note(to);
}




template <typename CopyOut>
int current_id(int fd, uint64_t addr, CopyOut&& copy_out) {
  namespace d = idroid::darwin;
  if (!watched(fd)) return d::ENOTTY_;
  if (!addr) return d::EFAULT_;
  return copy_out(addr, &kNoEvent, kIdBytes) ? 0 : d::EFAULT_;
}

}
