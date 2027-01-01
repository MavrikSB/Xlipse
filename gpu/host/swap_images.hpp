// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <iterator>
#include <map>
#include <mutex>

struct DisplayColorState {
  bool applied = false;
  float matrix[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};

  bool same_as(const DisplayColorState& o) const {
    return applied == o.applied && memcmp(matrix, o.matrix, sizeof matrix) == 0;
  }
};

class SwapImages {
 public:
  void posted(uint32_t swap, int64_t now_ns, uint64_t not_before_ns,
              const DisplayColorState& color = {}) {
    std::lock_guard<std::mutex> hold(lock_);
    presents_.push_back({swap, now_ns, not_before_ns, 0, color, 0});
    if (presents_.size() > kKept) {
      ++forgotten_;
      presents_.pop_front();
    }
  }

  void bind(uint32_t swap, uint64_t seqno) {
    std::lock_guard<std::mutex> hold(lock_);
    if (!presents_.empty() && presents_.back().swap == swap && !presents_.back().seqno)
      presents_.back().seqno = seqno;
  }

  void refused(uint64_t seqno) {
    std::lock_guard<std::mutex> hold(lock_);
    for (auto it = presents_.begin(); it != presents_.end(); ++it)
      if (it->seqno == seqno) {
        presents_.erase(it);
        break;
      }
  }

  void drawn(uint64_t seqno, int64_t now_ns) {
    std::lock_guard<std::mutex> hold(lock_);
    for (Present& present : presents_)
      if (present.seqno == seqno) {
        present.drawn_ns = now_ns;
        break;
      }
  }

  uint32_t image(int64_t queued_ns, int64_t now_ns, uint64_t* not_before_ns, bool* sure,
                 DisplayColorState* out_color = nullptr) {
    std::lock_guard<std::mutex> hold(lock_);
    *not_before_ns = 0;
    *sure = false;
    if (out_color) *out_color = {};
    const bool timed = presents_.empty() ||
                       (queued_ns >= presents_.front().posted_ns - 1000000000LL && queued_ns <= now_ns);
    size_t may = presents_.size();
    if (timed) {
      may = 0;
      while (may < presents_.size() && presents_[may].posted_ns <= queued_ns) ++may;
      for (size_t i = may; i-- > 0;)
        if (presents_[i].drawn_ns && presents_[i].drawn_ns <= queued_ns) {
          presents_.erase(presents_.begin(), presents_.begin() + static_cast<std::ptrdiff_t>(i));
          may -= i;
          forgotten_ = 0;
          break;
        }
    }
    if (forgotten_) {
      --forgotten_;
      return 0;
    }
    if (may == 0) return 0;
    if (out_color) {
      const DisplayColorState first_color = presents_.front().color;
      bool color_unanimous = true;
      for (size_t i = 1; i < may; ++i) {
        if (!presents_[i].color.same_as(first_color)) {
          color_unanimous = false;
          break;
        }
      }
      if (color_unanimous) *out_color = first_color;
    }
    const uint32_t swap = presents_.front().swap;
    const uint64_t time = presents_.front().not_before_ns;
    presents_.pop_front();
    if (may == 1 && timed) {
      *sure = true;
      *not_before_ns = time;
    }
    return swap;
  }

  size_t waiting() const {
    std::lock_guard<std::mutex> hold(lock_);
    return presents_.size();
  }

 private:
  struct Present {
    uint32_t swap;
    int64_t posted_ns;
    uint64_t not_before_ns;
    int64_t drawn_ns;
    DisplayColorState color;
    uint64_t seqno;
  };
  mutable std::mutex lock_;
  static constexpr size_t kKept = 16;
  std::deque<Present> presents_;
  uint32_t forgotten_ = 0;
};

class FrameSwaps {
 public:
  uint32_t sent(uint32_t seq, uint32_t swap, bool timed, uint64_t sent_ns = 0) {
    frames_[seq] = {swap, timed, sent_ns};
    if (frames_.size() <= kAwaited) return 0;
    const uint32_t oldest = frames_.begin()->second.swap;
    frames_.erase(frames_.begin());
    return oldest;
  }

  uint32_t on_glass(uint32_t seq, bool* timed, uint64_t* sent_ns = nullptr) {
    if (sent_ns) *sent_ns = 0;
    *timed = false;
    const auto it = frames_.find(seq);
    if (it == frames_.end()) return 0;
    const uint32_t swap = it->second.swap;
    *timed = it->second.timed;
    if (sent_ns && *timed) *sent_ns = it->second.sent_ns;
    frames_.erase(frames_.begin(), std::next(it));
    return swap;
  }

  void clear() { frames_.clear(); }

  size_t awaited() const { return frames_.size(); }

 private:
  struct Frame {
    uint32_t swap;
    bool timed;
    uint64_t sent_ns;
  };
  static constexpr size_t kAwaited = 8;
  std::map<uint32_t, Frame> frames_;
};
