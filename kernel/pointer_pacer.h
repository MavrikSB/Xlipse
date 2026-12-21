// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "hostlink.h"

namespace idroid::hostlink {







class PointerPacer {
 public:
  explicit PointerPacer(int hz) : period_(1'000'000 / (hz > 0 ? hz : 60)) {}

  struct Source {
    bool active = false;
    uint32_t buttons = 0, pad = 0, touch = 0;
  };

  uint64_t deadline(int fd) const {
    return count_ && samples_[0].source == fd ? next_ : 0;
  }

  template <class Emit>
  void flush(Emit emit) {
    if (count_) {
      deliver(emit);
      next_ += period_;
    }
  }

  template <class Emit>
  void submit(Source& source, const Input& in, uint64_t now, Emit emit, uint64_t tick = 0) {
    const bool pointer = in.kind == Input::kPointer;



    const bool contact = in.kind == Input::kTrackpad || in.kind == Input::kTouch;
    if (!source.active && (pointer || contact)) {
      source.active = true;
      ++sources_;
    }
    if (in.kind == Input::kDisconnected && source.active) {
      source = {};
      --sources_;
    }
    const bool move = pointer && in.b == 1 && in.a == source.buttons;
    const bool hover = move && !source.buttons && !source.pad && !source.touch;
    if (pointer) source.buttons = in.a;
    if (contact && in.a < 2) {
      auto& down = in.kind == Input::kTrackpad ? source.pad : source.touch;
      if (in.b < 2) down |= 1u << in.a;
      else down &= ~(1u << in.a);
    }
    const bool pad = in.kind == Input::kTrackpad && in.a == 0 && in.b == 1 &&
                     !((source.pad | source.touch) & 2);
    if (sources_ > 1 || !(move || pad)) {
      flush(emit);
      next_ = 0;
      emit(in);
      return;
    }
    if (pad != pad_) {
      flush(emit);
      next_ = 0;
      pad_ = pad;
    }
    if (move && tick) align(now, tick);


    if (now + period_ / 8 < next_) {
      if (hover) count_ = 0;
      Input& saved = samples_[count_++];
      saved = in;
      if (!saved.time_ns) saved.time_ns = now * 1000;
      if (count_ == kCapacity) deliver(emit);
      return;
    }
    if (hover) count_ = 0;
    else deliver(emit);
    if (!next_ || now >= next_ + period_) next_ = now;
    next_ += period_;
    emit(in);
  }

 private:



  void align(uint64_t now, uint64_t tick) {
    const uint64_t gap = now - last_;
    if (!next_ || gap > period_ * 3 / 2) {
      aligned_ = false;
      misses_ = 0;
      previous_ = 0;
    } else if (!aligned_ && tick <= now && now - tick < period_) {
      if (gap < period_ * 2 / 3 && tick >= last_) {
        next_ = tick + period_ / 2;
        aligned_ = true;
      } else if (previous_ && tick > previous_ + period_ * 3 / 2 &&
                 now - tick >= period_ * 2 / 3 && ++misses_ >= 2) {
        next_ = tick + period_ + period_ / 6;
        aligned_ = true;
      }
    }
    last_ = now;
    previous_ = tick;
  }

  template <class Emit>
  void deliver(Emit emit) {
    for (unsigned i = 0; i < count_; ++i) emit(samples_[i]);
    count_ = 0;
  }

  static constexpr unsigned kCapacity = 8;
  uint64_t period_, next_ = 0;
  uint64_t last_ = 0, previous_ = 0;
  unsigned misses_ = 0;
  bool aligned_ = false;
  unsigned sources_ = 0;
  bool pad_ = false;
  unsigned count_ = 0;
  Input samples_[kCapacity]{};
};

}
