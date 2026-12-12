// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <dirent.h>
#include <dlfcn.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/types.h>
#include <time.h>

#include <algorithm>
#include <mutex>
#include <vector>

class FrameHint {
 public:
  explicit FrameHint(void (*say)(const char* fmt, ...)) : say_(say) {}

  void report(int64_t actual_ns, int64_t period_ns) {
    if (actual_ns <= 0 || period_ns <= 0 || actual_ns >= kSecondNs) return;
    std::lock_guard<std::mutex> hold(lock_);
    if (!load()) return;
    const int64_t now = now_ns();
    if (now - threads_at_ >= kSecondNs) update_threads(now);
    if (!session_) return;
    if (period_ns != target_ns_ && update_target_(session_, period_ns) == 0) target_ns_ = period_ns;
    report_(session_, actual_ns);
    note(now, actual_ns);
  }

 private:
  using GetManager = void* (*)();
  using CreateSession = void* (*)(void* manager, const int32_t* tids, size_t size, int64_t target_ns);
  using UpdateTarget = int (*)(void* session, int64_t target_ns);
  using ReportActual = int (*)(void* session, int64_t actual_ns);
  using CloseSession = void (*)(void* session);
  using SetThreads = int (*)(void* session, const pid_t* tids, size_t size);

  static constexpr int64_t kSecondNs = 1000000000;
  static constexpr size_t kTimes = 256;

  static int64_t now_ns() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * kSecondNs + ts.tv_nsec;
  }

  bool load() {
    if (loaded_) return manager_ != nullptr;
    loaded_ = true;
    void* lib = dlopen("libandroid.so", RTLD_NOW);
    if (!lib) return false;
    auto get_manager = reinterpret_cast<GetManager>(dlsym(lib, "APerformanceHint_getManager"));
    create_ = reinterpret_cast<CreateSession>(dlsym(lib, "APerformanceHint_createSession"));
    update_target_ = reinterpret_cast<UpdateTarget>(dlsym(lib, "APerformanceHint_updateTargetWorkDuration"));
    report_ = reinterpret_cast<ReportActual>(dlsym(lib, "APerformanceHint_reportActualWorkDuration"));
    close_ = reinterpret_cast<CloseSession>(dlsym(lib, "APerformanceHint_closeSession"));
    set_threads_ = reinterpret_cast<SetThreads>(dlsym(lib, "APerformanceHint_setThreads"));
    if (!get_manager || !create_ || !update_target_ || !report_ || !close_) {
      say_("the frame hint: this Android has no performance hints");
      return false;
    }
    manager_ = get_manager();
    if (!manager_) say_("the frame hint: no performance hint manager");
    return manager_ != nullptr;
  }

  static std::vector<int32_t> threads() {
    std::vector<int32_t> tids;
    DIR* dir = opendir("/proc/self/task");
    if (!dir) return tids;
    while (dirent* e = readdir(dir))
      if (e->d_name[0] >= '0' && e->d_name[0] <= '9') tids.push_back(atoi(e->d_name));
    closedir(dir);
    std::sort(tids.begin(), tids.end());
    return tids;
  }

  void update_threads(int64_t now) {
    threads_at_ = now;
    std::vector<int32_t> tids = threads();
    if (tids.empty() || tids == tids_) return;
    if (session_ && set_threads_ && set_threads_(session_, tids.data(), tids.size()) == 0) {
      tids_ = std::move(tids);
      return;
    }
    if (session_) close_(session_);
    session_ = create_(manager_, tids.data(), tids.size(), target_ns_ ? target_ns_ : kSecondNs / 60);
    if (!session_ && !refused_) say_("the frame hint: the session of %zu threads was refused", tids.size());
    refused_ = !session_;
    tids_ = session_ ? std::move(tids) : std::vector<int32_t>();
  }

  void note(int64_t now, int64_t actual_ns) {
    if (times_.size() < kTimes) times_.push_back(actual_ns);
    if (!since_) since_ = now;
    if (now - since_ < kSecondNs) return;
    std::sort(times_.begin(), times_.end());
    say_("the frame hint: %zu frames in %.2f s took %.1f ms from swap to picture at the median (longest %.1f) "
         "against %.2f ms; %zu threads",
         times_.size(), (now - since_) / 1e9, times_[times_.size() / 2] / 1e6, times_.back() / 1e6,
         target_ns_ / 1e6, tids_.size());
    times_.clear();
    since_ = now;
  }

  void (*say_)(const char* fmt, ...);
  std::mutex lock_;
  bool loaded_ = false, refused_ = false;
  void* manager_ = nullptr;
  void* session_ = nullptr;
  CreateSession create_ = nullptr;
  UpdateTarget update_target_ = nullptr;
  ReportActual report_ = nullptr;
  CloseSession close_ = nullptr;
  SetThreads set_threads_ = nullptr;
  std::vector<int32_t> tids_;
  int64_t threads_at_ = 0;
  int64_t target_ns_ = 0;
  int64_t since_ = 0;
  std::vector<int64_t> times_;
};
