// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>

class DisplayGate {
 public:
  enum class State {
    kFallback,
    kShowing,
    kHidden,
  };

  static constexpr bool is_hidden_showing(bool compatible, bool showing, uint32_t flags,
                                          uint32_t hidden_flag) {
    return compatible && !showing && (flags & hidden_flag) != 0;
  }

  static constexpr State classify(bool linked, bool retired, bool showing, bool hidden_by_app) {
    if (!linked || retired) return State::kFallback;
    if (showing) return State::kShowing;
    if (hidden_by_app) return State::kHidden;
    return State::kFallback;
  }

  bool showing() const {
    std::lock_guard<std::mutex> hold(lock_);
    return state_ == State::kShowing;
  }

  void set_state(State next) {
    bool wake = false;
    {
      std::lock_guard<std::mutex> hold(lock_);
      if (state_ == next) return;
      wake = state_ == State::kHidden;
      state_ = next;
    }
    if (wake) changed_.notify_all();
  }

  bool wait_until_showing(std::chrono::milliseconds timeout, bool* still_hidden = nullptr) {
    std::unique_lock<std::mutex> hold(lock_);
    if (still_hidden) *still_hidden = false;
    if (state_ == State::kShowing) return true;
    if (state_ != State::kHidden) return false;
    if (timeout <= std::chrono::milliseconds::zero()) {
      if (still_hidden) *still_hidden = true;
      return false;
    }
    changed_.wait_for(hold, timeout, [this] { return state_ != State::kHidden; });
    if (state_ == State::kShowing) return true;
    if (still_hidden) *still_hidden = (state_ == State::kHidden);
    return false;
  }

 private:
  mutable std::mutex lock_;
  std::condition_variable changed_;
  State state_ = State::kFallback;
};
