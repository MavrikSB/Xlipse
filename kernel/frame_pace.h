// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstdint>

namespace idroid {





class FramePace {
 public:
  static constexpr uint64_t kWayNs = 2 * (1000000000ull / 60);
  static constexpr uint32_t kDeepest = 7;

  static uint32_t most(uint64_t period) {
    if (!period) return 0;
    const uint64_t whole = (kWayNs + period / 8) / period;
    return whole < 2 ? 0 : static_cast<uint32_t>(std::min<uint64_t>(whole - 1, kDeepest));
  }



  uint64_t not_before(uint32_t swap, uint64_t asked, uint64_t given, uint64_t lead, uint64_t period) {
    if (!period || !asked || !lead) return 0;
    if (period != period_ || given < given_ || given - given_ >= 120 * period) {
      *this = {};
      period_ = period;
    } else if (given - given_ >= 4 * period) {


      if (later_ && spare_ >= 4) --later_;
      clear_votes();
      for (auto& f : pending_) f = {};
    }
    given_ = given;
    pending_[swap % kSlots] = {swap, later_, asked, given, lead, 0};
    const uint64_t target = asked + later_ * period;
    return target > period / 4 ? target - period / 4 : 0;
  }



  void returned(uint32_t swap, uint64_t now) {
    auto& f = pending_[swap % kSlots];
    if (f.swap == swap && f.asked) f.reply = now;
  }




  void shown(uint32_t swap, uint64_t glass, uint64_t age, uint64_t transit,
             bool has_slack = false, int64_t slack = 0) {
    auto& slot = pending_[swap % kSlots];
    if (!slot.asked || slot.swap != swap) return;
    const Pending f = slot;
    slot = {};
    if (!glass || glass <= last_ || glass < f.given || glass - f.given > 16 * period_) return;
    last_ = glass;
    const bool sent = age && age <= glass - f.given;
    const bool sample = sent && transit && transit < age && transit <= 2 * period_;
    if (sample) {
      samples_[next_] = transit;
      next_ = (next_ + 1) % kWindow;
      if (count_ < kWindow) ++count_;
      uint64_t sorted[kWindow];
      std::copy_n(samples_, count_, sorted);

      const unsigned tail = (count_ - 1) * 9 / 10;
      std::nth_element(sorted, sorted + tail, sorted + count_);
      budget_ = sorted[tail];
      missing_ = 0;
    } else if (++missing_ >= kWindow) {
      budget_ = next_ = count_ = 0;
    }
    if (f.kept != later_) return;

    const int64_t period = period_;
    const int64_t target = f.asked + later_ * period_;
    const bool late = int64_t(glass) > target + period / 2;
    const bool estimate = sent && count_ >= 4;
    const bool reply = f.reply >= f.given && f.reply <= glass;
    const int64_t ready = estimate ? glass - age + budget_ : reply ? f.reply : glass;
    const int64_t room = target - int64_t(f.lead) - ready;


    const bool miss = late || (estimate && room < 0) || (has_slack && slack < 0);
    const int64_t reserve = period / 12;
    const bool spare = (estimate || reply) && room >= period + reserve &&
                       (!has_slack || slack >= period + reserve);
    votes_ = ((votes_ << 1) | unsigned(miss)) & 0x3fu;
    spare_ = !miss && spare ? std::min(spare_ + 1, 16u) : 0;
    if (later_ < most(period_) && __builtin_popcount(votes_) >= 3) {
      ++later_;
      clear_votes();
    } else if (later_ && spare_ >= 16) {
      --later_;
      clear_votes();
    }
  }

  uint32_t later() const { return later_; }
  uint64_t budget_ns() const { return budget_; }

 private:
  void clear_votes() { votes_ = spare_ = 0; }
  struct Pending {
    uint32_t swap, kept;
    uint64_t asked, given, lead, reply;
  };
  static constexpr unsigned kSlots = 32, kWindow = 32;
  Pending pending_[kSlots]{};
  uint64_t samples_[kWindow]{};
  uint64_t period_ = 0, given_ = 0, last_ = 0, budget_ = 0;
  unsigned next_ = 0, count_ = 0, missing_ = 0;
  uint32_t later_ = 0, votes_ = 0, spare_ = 0;
};

}
