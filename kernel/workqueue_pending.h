// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstdint>

namespace idroid::threads {

constexpr uint32_t kFlagWorkloop = 0x00400000;
constexpr uint32_t kFlagKevent = 0x00080000;
constexpr uint32_t kFlagManager = 0x00100000;
constexpr uint32_t kFlagOvercommit = 0x00010000;

struct Request {
  uint32_t upcall_flags = 0;
  uint64_t wl_id = 0;
  uint32_t sched_qos = 0;

  bool constrained() const {
    return !(upcall_flags & (kFlagOvercommit | kFlagKevent | kFlagWorkloop | kFlagManager));
  }
};



class PendingRequests {
 public:
  static constexpr uint32_t kCapacity = 1024;

  bool push(const Request& rq) {
    if (!count_) {
      front_ = rq;
      count_ = 1;
      return true;
    }
    if (count_ == kCapacity) return false;
    ++count_;
    if (rq.constrained()) {
      limited_[limited_tail_++ % kCapacity] = rq;
    } else {



      const auto index = ready_tail_++ % kCapacity;
      fence_[index] = limited_tail_;
      ready_[index] = rq;
    }
    return true;
  }

  unsigned size() const { return count_; }



  void undo_constrained_push() {
    if (--count_) --limited_tail_;
  }

  bool pop(bool allow_constrained, Request& out) {
    if (!count_) return false;
    if (!allow_constrained && front_.constrained()) {
      if (ready_head_ == ready_tail_) return false;
      out = ready_[ready_head_++ % kCapacity];
      --count_;
      return true;
    }
    out = front_;
    if (--count_ == 0) return true;


    if (ready_head_ != ready_tail_ && limited_head_ == fence_[ready_head_ % kCapacity])
      front_ = ready_[ready_head_++ % kCapacity];
    else
      front_ = limited_[limited_head_++ % kCapacity];
    return true;
  }

  void clear() {
    count_ = 0;
    limited_head_ = limited_tail_ = ready_head_ = ready_tail_ = 0;
  }

  unsigned limited_count() const {
    return static_cast<uint16_t>(limited_tail_ - limited_head_) + (count_ && front_.constrained());
  }

 private:

  static_assert(kCapacity <= UINT16_MAX && (kCapacity & (kCapacity - 1)) == 0);



  uint32_t count_ = 0;
  uint16_t limited_head_ = 0, limited_tail_ = 0;
  uint16_t ready_head_ = 0, ready_tail_ = 0;
  Request front_{};
  Request limited_[kCapacity]{}, ready_[kCapacity]{};
  uint16_t fence_[kCapacity]{};
};





template <unsigned MaxWorkloops>
class EventOverflow {
 public:
  unsigned size() const { return count_; }

  bool push(PendingRequests& queue, const Request& rq) {
    const bool workq = (rq.upcall_flags & kFlagKevent) && !(rq.upcall_flags & kFlagWorkloop);
    const bool manager = rq.upcall_flags & kFlagManager;



    if (workq && position_[manager]) {
      if (position_[!manager] > position_[manager]) --position_[!manager];
      position_[manager] = 0;
      --count_;
    }
    if (queue.push(rq)) return true;
    if (!(rq.upcall_flags & kFlagKevent)) return false;



    const auto limited = queue.limited_count();
    const Event e{rq.wl_id, rq.upcall_flags, rq.sched_qos,
                  static_cast<uint16_t>(limited_done_ + limited),
                  static_cast<uint16_t>(ready_done_ + PendingRequests::kCapacity - limited)};
    if (workq) {
      position_[manager] = count_ + 1;
      classes_[manager] = e;
    } else {
      const auto workloops = count_ - (position_[0] != 0) - (position_[1] != 0);
      if (workloops == MaxWorkloops) return false;
      entries_[(head_ + workloops) % MaxWorkloops] = e;
    }
    ++count_;
    return true;
  }

  bool pop(PendingRequests& queue, bool allow, Request& out, const std::atomic<bool> (&requested)[2]) {
    while (count_) {
      const bool manager = position_[1] == 1;
      const bool workq = manager || position_[0] == 1;
      const auto& e = workq ? classes_[manager] : entries_[head_];
      if (e.ready != ready_done_ || (allow && e.limited != limited_done_)) {
        if (!queue.pop(allow, out)) return false;
        if (out.constrained()) ++limited_done_;
        else ++ready_done_;
        return true;
      }
      --count_;
      for (auto& pos : position_)
        if (pos) --pos;
      if (workq) {
        if (!requested[manager].load()) continue;
      } else {
        head_ = (head_ + 1) % MaxWorkloops;
      }
      out = {e.flags, e.id, e.sched_qos};
      return true;
    }
    return queue.pop(allow, out);
  }

  void clear() {
    head_ = count_ = limited_done_ = ready_done_ = 0;
    position_[0] = position_[1] = 0;
  }

 private:



  struct Event {
    uint64_t id;
    uint32_t flags;
    uint32_t sched_qos;
    uint16_t limited, ready;
  };
  unsigned head_ = 0, count_ = 0;
  uint16_t limited_done_ = 0, ready_done_ = 0;
  unsigned position_[2]{};
  Event classes_[2]{}, entries_[MaxWorkloops]{};
};

}
