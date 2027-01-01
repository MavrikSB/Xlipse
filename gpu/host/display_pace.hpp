// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

class DisplayPace {
 public:
  using ReleaseFn = void (*)(void* ctx, uint64_t name, uint64_t value);
  using AdmitFn = bool (*)(void* ctx, uint64_t name);

  DisplayPace() = default;
  ~DisplayPace() { stop(); }
  DisplayPace(const DisplayPace&) = delete;
  DisplayPace& operator=(const DisplayPace&) = delete;

  static constexpr bool is_throttled(int64_t guest_period_ns, int64_t live_period_ns) {
    return guest_period_ns > 0 && live_period_ns > guest_period_ns + guest_period_ns / 8;
  }

  void set_release_callback(ReleaseFn fn, void* ctx, AdmitFn admit = nullptr) {
    std::lock_guard<std::mutex> hold(lock_);
    release_fn_ = fn;
    release_ctx_ = ctx;
    admit_fn_ = admit;
  }

  void set_period(int64_t live_period_ns) {
    bool wake = false;
    {
      std::lock_guard<std::mutex> hold(lock_);
      if (live_period_ns_ == live_period_ns) return;
      wake = true;
      live_period_ns_ = live_period_ns;
      if (live_period_ns_ <= 0) last_release_ = {};
    }
    if (wake) changed_.notify_all();
  }

  void set_active(bool active) {
    bool wake = false;
    {
      std::lock_guard<std::mutex> hold(lock_);
      if (active_ == active) return;
      active_ = active;
      if (!active_) {
        last_release_ = {};
        wake = true;
      }
    }
    if (wake) changed_.notify_all();
  }

  bool defer_release(uint64_t guest_period_ns, uint64_t name, uint64_t value) {
    const int64_t guest_ns = static_cast<int64_t>(guest_period_ns);
    std::unique_lock<std::mutex> hold(lock_);
    if (closing_.count(name)) {
      changed_.wait(hold, [this, name] { return !name_in_flight_locked(name); });
      return false;
    }
    if (stop_ || guest_ns <= 0 || !release_fn_ || !active_ ||
        !is_throttled(guest_ns, live_period_ns_)) {
      last_release_ = {};
      flush_all_locked(hold);
      return false;
    }
    if (admit_fn_ && !admit_fn_(release_ctx_, name)) {
      changed_.wait(hold, [this, name] { return !name_in_flight_locked(name); });
      return false;
    }
    const auto now = Clock::now();
    const auto period = std::chrono::nanoseconds(live_period_ns_);
    if (pending_.empty() &&
        (last_release_ == Clock::time_point{} || now - last_release_ >= period)) {
      ++idle_waiters_;
      changed_.wait(hold, [this] { return in_flight_ == 0; });
      --idle_waiters_;
      if (closing_.count(name) || (admit_fn_ && !admit_fn_(release_ctx_, name))) return false;
      if (stop_ || !release_fn_ || !active_ ||
          !is_throttled(guest_ns, live_period_ns_)) {
        last_release_ = {};
        flush_all_locked(hold);
        return false;
      }
      if (pending_.empty()) {
        const auto live_period = std::chrono::nanoseconds(live_period_ns_);
        const auto after = Clock::now();
        if (last_release_ == Clock::time_point{} || after - last_release_ >= live_period) {
          if (last_release_ == Clock::time_point{} || after - last_release_ >= live_period * 2) {
            last_release_ = after;
          } else {
            last_release_ += live_period;
          }
          return false;
        }
      }
    }
    pending_.push_back({guest_ns, name, value});
    ensure_worker_locked();
    changed_.notify_all();
    return true;
  }

  void begin_unname(uint64_t name) {
    std::unique_lock<std::mutex> hold(lock_);
    closing_.insert(name);
    if (!has_pending_name_locked(name) && !name_in_flight_locked(name)) return;
    changed_.wait(hold, [this, name] { return !name_in_flight_locked(name); });
    std::vector<Item> matched;
    for (auto it = pending_.begin(); it != pending_.end();) {
      if (it->name == name) {
        matched.push_back(*it);
        it = pending_.erase(it);
      } else {
        ++it;
      }
    }
    if (matched.empty()) return;
    emit_locked(hold, matched);
  }

  void end_unname(uint64_t name) {
    std::lock_guard<std::mutex> hold(lock_);
    closing_.erase(name);
  }

  bool is_stopped() const {
    std::lock_guard<std::mutex> hold(lock_);
    return stop_;
  }

  bool has_idle_waiter() const {
    std::lock_guard<std::mutex> hold(lock_);
    return idle_waiters_ > 0;
  }

  void stop() {
    std::thread worker;
    {
      std::unique_lock<std::mutex> hold(lock_);
      if (stop_) return;
      stop_ = true;
      worker = std::move(worker_);
    }
    changed_.notify_all();
    if (worker.joinable()) worker.join();
    std::unique_lock<std::mutex> hold(lock_);
    flush_all_locked(hold);
  }

 private:
  using Clock = std::chrono::steady_clock;
  struct Item {
    int64_t guest_ns;
    uint64_t name;
    uint64_t value;
  };

  bool name_in_flight_locked(uint64_t name) const {
    return std::find(in_flight_names_.begin(), in_flight_names_.end(), name) !=
           in_flight_names_.end();
  }

  bool has_pending_name_locked(uint64_t name) const {
    for (const Item& item : pending_) {
      if (item.name == name) return true;
    }
    return false;
  }

  void emit_locked(std::unique_lock<std::mutex>& hold, const std::vector<Item>& items) {
    const ReleaseFn fn = release_fn_;
    void* const ctx = release_ctx_;
    if (!fn || items.empty()) return;
    ++in_flight_;
    for (const Item& item : items) in_flight_names_.push_back(item.name);
    hold.unlock();
    for (const Item& item : items) fn(ctx, item.name, item.value);
    hold.lock();
    for (const Item& item : items) {
      auto it = std::find(in_flight_names_.begin(), in_flight_names_.end(), item.name);
      if (it != in_flight_names_.end()) in_flight_names_.erase(it);
    }
    --in_flight_;
    changed_.notify_all();
  }

  void flush_all_locked(std::unique_lock<std::mutex>& hold) {
    changed_.wait(hold, [this] { return in_flight_ == 0; });
    if (pending_.empty()) return;
    std::vector<Item> all(pending_.begin(), pending_.end());
    pending_.clear();
    emit_locked(hold, all);
  }

  void ensure_worker_locked() {
    if (worker_.joinable() || stop_) return;
    worker_ = std::thread([this] { worker_loop(); });
  }

  void worker_loop() {
    std::unique_lock<std::mutex> hold(lock_);
    for (;;) {
      changed_.wait(hold, [this] {
        return (stop_ && pending_.empty()) || (!pending_.empty() && in_flight_ == 0);
      });
      if (stop_ && pending_.empty()) return;

      const Item front = pending_.front();
      if (stop_ || !active_ || !is_throttled(front.guest_ns, live_period_ns_)) {
        last_release_ = {};
        std::vector<Item> all(pending_.begin(), pending_.end());
        pending_.clear();
        emit_locked(hold, all);
        continue;
      }

      const auto period = std::chrono::nanoseconds(live_period_ns_);
      const auto now = Clock::now();
      const auto due =
          last_release_ == Clock::time_point{} ? now : (last_release_ + period);
      if (now >= due) {
        pending_.pop_front();
        if (last_release_ == Clock::time_point{} || now - last_release_ >= period * 2) {
          last_release_ = now;
        } else {
          last_release_ += period;
        }
        std::vector<Item> one = {front};
        emit_locked(hold, one);
      } else {
        changed_.wait_until(hold, due);
      }
    }
  }

  mutable std::mutex lock_;
  std::condition_variable changed_;
  ReleaseFn release_fn_ = nullptr;
  void* release_ctx_ = nullptr;
  AdmitFn admit_fn_ = nullptr;
  int64_t live_period_ns_ = 0;
  bool active_ = false;
  bool stop_ = false;
  int in_flight_ = 0;
  size_t idle_waiters_ = 0;
  std::vector<uint64_t> in_flight_names_;
  std::set<uint64_t> closing_;
  Clock::time_point last_release_{};
  std::deque<Item> pending_;
  std::thread worker_;
};
