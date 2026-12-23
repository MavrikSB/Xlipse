// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstdint>

namespace idroid {






class FramePhase {
 public:
  uint64_t lead(uint64_t measured) const { return active_ ? lead_ : measured; }

  void observe(uint64_t glass, uint64_t period, uint64_t measured, int64_t slack, bool valid) {
    if (period && period == period_ && glass <= last_) return;
    if (!period || !measured || period != period_ || glass - last_ > 300 * period) {
      *this = {};
      period_ = period;
    }


    if (glass - last_ > 6 * period) next_ = count_ = 0;
    last_ = glass;
    if (!valid || !period || !measured || slack < -int64_t(period) || slack > int64_t(3 * period)) {
      if (++missing_ >= kWindow) *this = {};
      return;
    }
    missing_ = 0;
    samples_[next_] = int64_t(lead(measured)) - slack;
    next_ = (next_ + 1) % kWindow;
    if (count_ < kWindow) ++count_;
    if (count_ < kWindow || next_ % 8) return;

    int64_t sorted[kWindow];
    std::copy_n(samples_, kWindow, sorted);

    constexpr int kTail = kWindow - 2;
    std::sort(sorted, sorted + kWindow);
    const int64_t floor = period / 8;
    const int64_t ceiling = measured;
    if (ceiling <= floor) {
      active_ = false;
      return;
    }



    const int64_t spread = sorted[kWindow * 9 / 10] - sorted[kWindow / 10];
    const int64_t target = std::clamp(sorted[kTail] + std::max(int64_t(period / 5), spread), floor, ceiling);

    goal_ = goal_ ? (goal_ * 3 + target) / 4 : target;
    const int64_t goal = std::clamp(goal_, floor, ceiling);
    const int64_t old = lead(measured);
    const int64_t step = period / 12;
    if (goal > old + step || goal < old - step) {
      lead_ = std::clamp(goal, old - step, old + step);
      active_ = true;
    }
  }

 private:
  static constexpr unsigned kWindow = 32;
  int64_t goal_ = 0;
  int64_t samples_[kWindow]{};
  unsigned next_ = 0, count_ = 0, missing_ = 0;
  uint64_t period_ = 0, lead_ = 0, last_ = 0;
  bool active_ = false;
};

}
