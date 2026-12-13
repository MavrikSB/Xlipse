// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <atomic>
#include <cstdint>

namespace idroid::memobj {

class RegionNotes {
 public:
  void add(uint64_t lo, uint64_t hi) {
    if (hi <= lo) return;
    Guard g(lock_);
    drop(lo, hi);
    notes_[next_] = {lo, hi};
    next_ = (next_ + 1) % kNotes;
    used_.store(true, std::memory_order_release);
  }
  void forget(uint64_t lo, uint64_t hi) {
    if (!used_.load(std::memory_order_acquire)) return;
    Guard g(lock_);
    drop(lo, hi);
  }
  bool find(uint64_t at, uint64_t* lo, uint64_t* hi) {
    if (!used_.load(std::memory_order_acquire)) return false;
    Guard g(lock_);
    for (const Note& n : notes_)
      if (at >= n.lo && at < n.hi) {
        *lo = n.lo, *hi = n.hi;
        return true;
      }
    return false;
  }
  void clip(uint64_t at, uint64_t* lo, uint64_t* hi) {
    if (!used_.load(std::memory_order_acquire)) return;
    Guard g(lock_);
    for (const Note& n : notes_) {
      if (n.lo == n.hi) continue;
      if (n.hi <= at && n.hi > *lo) *lo = n.hi;
      if (n.lo > at && n.lo < *hi) *hi = n.lo;
    }
  }
  void reset(bool keep) {
    lock_.clear(std::memory_order_relaxed);
    if (keep) return;
    for (Note& n : notes_) n = {};
    next_ = 0;
    used_.store(false, std::memory_order_relaxed);
  }

 private:
  struct Note {
    uint64_t lo, hi;
  };
  struct Guard {
    explicit Guard(std::atomic_flag& l) : l_(l) { while (l_.test_and_set(std::memory_order_acquire)) {} }
    ~Guard() { l_.clear(std::memory_order_release); }
    std::atomic_flag& l_;
  };
  void drop(uint64_t lo, uint64_t hi) {
    for (Note& n : notes_)
      if (n.lo < hi && n.hi > lo) n = {};
  }
  static constexpr int kNotes = 64;
  Note notes_[kNotes] = {};
  int next_ = 0;
  std::atomic<bool> used_{false};
  std::atomic_flag lock_ = ATOMIC_FLAG_INIT;
};

}
