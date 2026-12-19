



































































#pragma once
#include <cstddef>
#include <cstdint>
#include <deque>
#include <iterator>
#include <map>

class SwapImages {
 public:


  void posted(uint32_t swap, int64_t now_ns, uint64_t not_before_ns) {
    presents_.push_back({swap, now_ns, not_before_ns, 0});
    if (presents_.size() > kKept) {


      ++forgotten_;
      presents_.pop_front();
    }
  }


  void refused(uint32_t swap) {
    for (auto it = presents_.begin(); it != presents_.end(); ++it)
      if (it->swap == swap) {
        presents_.erase(it);
        break;
      }
  }



  void drawn(uint32_t swap, int64_t now_ns) {
    for (Present& present : presents_)
      if (present.swap == swap) present.drawn_ns = now_ns;
  }






  uint32_t image(int64_t queued_ns, int64_t now_ns, uint64_t* not_before_ns, bool* sure) {
    *not_before_ns = 0;
    *sure = false;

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
    const uint32_t swap = presents_.front().swap;
    const uint64_t time = presents_.front().not_before_ns;

    presents_.pop_front();
    if (may == 1 && timed) {
      *sure = true;
      *not_before_ns = time;
    }
    return swap;
  }


  size_t waiting() const { return presents_.size(); }

 private:
  struct Present {
    uint32_t swap;
    int64_t posted_ns;
    uint64_t not_before_ns;
    int64_t drawn_ns;
  };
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
