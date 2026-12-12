// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <mutex>
#include <vector>

class FrameHint {
  using GetManager = void* (*)();
  using CreateSession = void* (*)(void* manager, const int32_t* tids, size_t size, int64_t target_ns);
  using UpdateTarget = int (*)(void* session, int64_t target_ns);
  using ReportActual = int (*)(void* session, int64_t actual_ns);
  using CloseSession = void (*)(void* session);
  using SetThreads = int (*)(void* session, const pid_t* tids, size_t size);
  using MaxThreads = int (*)(void* manager);

 public:
  struct Seams {
    std::vector<int32_t> (*threads)() = nullptr;
    int64_t (*now)() = nullptr;
    int32_t (*self)() = nullptr;
    bool (*library_thread)(int32_t tid) = nullptr;
    CreateSession create = nullptr;
    UpdateTarget update_target = nullptr;
    ReportActual report = nullptr;
    CloseSession close = nullptr;
    SetThreads set_threads = nullptr;
    MaxThreads max_threads = nullptr;
  };

  explicit FrameHint(void (*say)(const char* fmt, ...)) : say_(say) { defaults(); }

  FrameHint(void (*say)(const char* fmt, ...), const Seams& seams, void* manager)
      : say_(say), seams_(seams), manager_(manager) {
    defaults();
    loaded_ = true;
  }

  void report(int64_t actual_ns, int64_t period_ns) {
    if (actual_ns <= 0 || period_ns <= 0 || actual_ns >= kSecondNs) return;
    std::lock_guard<std::mutex> hold(lock_);
    if (!load()) return;
    const int64_t now = seams_.now();
    if (threads_at_ < 0 || now - threads_at_ >= kThreadRefreshNs) update_threads(now);
    if (!session_) return;
    const int64_t effective_target = (period_ns * 3) / 4;
    if (effective_target != target_ns_ && seams_.update_target(session_, effective_target) == 0)
      target_ns_ = effective_target;
    int64_t reported_ns = actual_ns;
    if (last_report_at_ >= 0 && now - last_report_at_ > kIdleGapNs)
      reported_ns = std::max(actual_ns, effective_target * 2);
    last_report_at_ = now;
    seams_.report(session_, reported_ns);
    note(now, actual_ns);
  }

 private:
  static constexpr int64_t kSecondNs = 1000000000;
  static constexpr int64_t kThreadRefreshNs = 2 * kSecondNs;
  static constexpr int64_t kIdleGapNs = 250000000;
  static constexpr size_t kTimes = 256;

  void defaults() {
    if (!seams_.threads) seams_.threads = &FrameHint::process_threads;
    if (!seams_.now) seams_.now = &FrameHint::now_ns;
    if (!seams_.self) seams_.self = &FrameHint::self_tid;
    if (!seams_.library_thread) seams_.library_thread = &FrameHint::library_thread;
  }

  static int64_t now_ns() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * kSecondNs + ts.tv_nsec;
  }

  static int32_t self_tid() { return static_cast<int32_t>(syscall(SYS_gettid)); }

  static bool library_thread(int32_t tid) {
    char path[48];
    snprintf(path, sizeof path, "/proc/self/task/%d/comm", tid);
    char comm[16] = {};
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    const ssize_t n = read(fd, comm, sizeof comm - 1);
    close(fd);
    return n > 0 && strncmp(comm, "reims-vgpu", 10) == 0;
  }

  bool load() {
    if (loaded_) return manager_ != nullptr;
    loaded_ = true;
    void* lib = dlopen("libandroid.so", RTLD_NOW);
    if (!lib) return false;
    auto get_manager = reinterpret_cast<GetManager>(dlsym(lib, "APerformanceHint_getManager"));
    seams_.create = reinterpret_cast<CreateSession>(dlsym(lib, "APerformanceHint_createSession"));
    seams_.update_target = reinterpret_cast<UpdateTarget>(dlsym(lib, "APerformanceHint_updateTargetWorkDuration"));
    seams_.report = reinterpret_cast<ReportActual>(dlsym(lib, "APerformanceHint_reportActualWorkDuration"));
    seams_.close = reinterpret_cast<CloseSession>(dlsym(lib, "APerformanceHint_closeSession"));
    seams_.set_threads = reinterpret_cast<SetThreads>(dlsym(lib, "APerformanceHint_setThreads"));
    seams_.max_threads =
        reinterpret_cast<MaxThreads>(dlsym(lib, "APerformanceHint_getMaxGraphicsPipelineThreadsCount"));
    if (!get_manager || !seams_.create || !seams_.update_target || !seams_.report || !seams_.close) {
      say_("the frame hint: this Android has no performance hints");
      return false;
    }
    manager_ = get_manager();
    if (!manager_) {
      say_("the frame hint: no performance hint manager");
      return false;
    }
    return true;
  }

  size_t platform_limit() {
    if (!seams_.max_threads || !manager_) return 0;
    const int max = seams_.max_threads(manager_);
    return max > 0 ? static_cast<size_t>(max) : 0;
  }

  static std::vector<int32_t> process_threads() {
    std::vector<int32_t> tids;
    DIR* dir = opendir("/proc/self/task");
    if (!dir) return tids;
    while (dirent* e = readdir(dir))
      if (e->d_name[0] >= '0' && e->d_name[0] <= '9') tids.push_back(atoi(e->d_name));
    closedir(dir);
    std::sort(tids.begin(), tids.end());
    return tids;
  }

  std::vector<int32_t> preferred() const {
    std::vector<int32_t> held_host, fresh_host, held_library, fresh_library;
    std::vector<int32_t> chosen;
    const int32_t self = seams_.self();
    for (int32_t tid : all_) {
      if (tid == self) {
        chosen.push_back(tid);
        continue;
      }
      const bool held = std::binary_search(tids_.begin(), tids_.end(), tid);
      if (seams_.library_thread(tid))
        (held ? held_library : fresh_library).push_back(tid);
      else
        (held ? held_host : fresh_host).push_back(tid);
    }
    for (const auto* list : {&held_host, &fresh_host, &held_library, &fresh_library})
      chosen.insert(chosen.end(), list->begin(), list->end());
    return chosen;
  }

  bool try_threads(const std::vector<int32_t>& want, size_t count) {
    if (session_) {
      if (seams_.set_threads(session_, want.data(), count) != 0) return false;
    } else {
      session_ = seams_.create(manager_, want.data(), count, target_ns_ ? target_ns_ : kSecondNs / 60);
      if (!session_) return false;
    }
    tids_.assign(want.begin(), want.begin() + count);
    std::sort(tids_.begin(), tids_.end());
    refused_ = false;
    if (count < want.size()) say_("the frame hint: the session takes %zu of the %zu threads", count, want.size());
    return true;
  }

  void update_threads(int64_t now) {
    threads_at_ = now;
    auto all = seams_.threads();
    if (all.empty() || all == all_) return;
    all_ = std::move(all);
    if (session_ && all_ == tids_) return;
    if (session_ && !seams_.set_threads) {
      seams_.close(session_);
      session_ = nullptr;
    }

    size_t n = all_.size();
    if (try_threads(all_, n)) return;
    if (n > 1) {
      const size_t cap = platform_limit();
      const auto ranked = preferred();
      while (n > 1) {
        n = cap && cap < n ? cap : (n + 1) / 2;
        if (try_threads(ranked, n)) return;
      }
    }
    if (!session_) tids_.clear();
    refused(all_.size());
  }

  void refused(size_t asked) {
    if (refused_) return;
    refused_ = true;
    say_("the frame hint: the session of %zu threads was refused", asked);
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
  Seams seams_;
  bool loaded_ = false, refused_ = false;
  void* manager_ = nullptr;
  void* session_ = nullptr;
  std::vector<int32_t> tids_;
  std::vector<int32_t> all_;
  int64_t threads_at_ = -1;
  int64_t last_report_at_ = -1;
  int64_t target_ns_ = 0;
  int64_t since_ = 0;
  std::vector<int64_t> times_;
};
