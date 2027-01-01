// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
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
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "guest_work.hpp"

class FrameHint {
  using GetManager = void* (*)();
  using CreateSession = void* (*)(void* manager, const int32_t* tids, size_t size, int64_t target_ns);
  using UpdateTarget = int (*)(void* session, int64_t target_ns);
  using ReportActual = int (*)(void* session, int64_t actual_ns);
  using CloseSession = void (*)(void* session);
  using SetThreads = int (*)(void* session, const pid_t* tids, size_t size);
  using MaxThreads = int (*)(void* manager);
  using NotifyWorkloadIncrease = int (*)(void* session, bool cpu, bool gpu, const char* debug_name);
  using PreferredRate = int64_t (*)(void* manager);

 public:
  enum class ThreadKind { kWindow, kFrame, kVgpu, kHost, kLibrary };

  enum class VgpuRole : uint8_t { kControl, kLane, kOther, kQueue, kClient };

  struct Thread {
    int32_t tid = 0;
    std::string comm;
    uint64_t ticks = 0;
    bool has_ticks = false;

    Thread() = default;
    Thread(int32_t id, std::string name) : tid(id), comm(std::move(name)) {}
    Thread(int32_t id, std::string name, uint64_t cpu_ticks)
        : tid(id), comm(std::move(name)), ticks(cpu_ticks), has_ticks(true) {}
  };

  static bool active_interval(int64_t gap_ns) { return gap_ns > 0 && gap_ns <= 50000000; }

  static bool busy_frame(int64_t gap_ns, int64_t actual_ns) {
    return actual_ns > gap_ns / 2 && actual_ns < kSecondNs;
  }

  static ThreadKind classify_comm(const char* comm) {
    if (strncmp(comm, "reims-vgpu.wind", 15) == 0) return ThreadKind::kWindow;
    if (strncmp(comm, "m2v-submit", 10) == 0 || strncmp(comm, "m2v-complete", 12) == 0 ||
        strncmp(comm, "gpu-service", 11) == 0 || strncmp(comm, "display-link", 12) == 0 ||
        strncmp(comm, "display-panvk", 13) == 0)
      return ThreadKind::kFrame;
    if (strncmp(comm, "rvg-control", 11) == 0 || strncmp(comm, "rvg-refresh", 11) == 0 ||
        strncmp(comm, "rvg-ring0-", 10) == 0 || matches_worker(comm, "rvg-queue", 9) ||
        matches_worker(comm, "rvg-lane", 8) || matches_worker(comm, "rvg-helper", 10) ||
        strncmp(comm, "rvg-surfaces-", 13) == 0 || matches_indexed(comm, "rvg-views-", 10) ||
        strncmp(comm, "rvg-into-pages-", 15) == 0 || strncmp(comm, "reims-vgpu.rt-h", 15) == 0 ||
        strncmp(comm, "reims-vgpu.page", 15) == 0 || strncmp(comm, "ImageReader-", 12) == 0 ||
        strncmp(comm, "mali-event-hand", 15) == 0 || matches_indexed(comm, "gpu-client-", 11))
      return ThreadKind::kVgpu;
    if (strncmp(comm, "reims-vgpu", 10) == 0 || strncmp(comm, "rvg-", 4) == 0)
      return ThreadKind::kLibrary;
    return ThreadKind::kHost;
  }

  static VgpuRole classify_vgpu_role(const char* comm) {
    if (!comm) return VgpuRole::kOther;
    if (strncmp(comm, "rvg-control", 11) == 0 || strncmp(comm, "rvg-refresh", 11) == 0 ||
        strncmp(comm, "rvg-ring0-", 10) == 0 || strncmp(comm, "reims-vgpu.rt-h", 15) == 0)
      return VgpuRole::kControl;
    if (matches_worker(comm, "rvg-lane", 8)) return VgpuRole::kLane;
    if (matches_worker(comm, "rvg-queue", 9)) return VgpuRole::kQueue;
    if (matches_indexed(comm, "gpu-client-", 11)) return VgpuRole::kClient;
    return VgpuRole::kOther;
  }

  static bool parse_proc_stat(const char* text, std::string* comm, uint64_t* ticks) {
    if (!text) return false;
    const char* lparen = strchr(text, '(');
    const char* rparen = lparen ? strrchr(lparen, ')') : nullptr;
    if (!rparen || rparen <= lparen) return false;
    const char* p = rparen + 1;
    if (*p != ' ' && *p != '\t') return false;
    uint64_t utime = 0, stime = 0;
    for (int field = 3; field <= 15; ++field) {
      while (*p == ' ' || *p == '\t') ++p;
      if (!*p || *p == '\n' || *p == '\r') return false;
      if (field == 3 && (*p == 'Z' || *p == 'X' || *p == 'x')) return false;
      if (field == 14 || field == 15) {
        if (*p < '0' || *p > '9') return false;
        errno = 0;
        char* end = nullptr;
        const unsigned long long v = strtoull(p, &end, 10);
        if (end == p || errno == ERANGE ||
            (*end != ' ' && *end != '\t' && *end != '\n' && *end != '\r' && *end != '\0'))
          return false;
        (field == 14 ? utime : stime) = static_cast<uint64_t>(v);
        p = end;
      } else {
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') ++p;
      }
    }
    if (comm) comm->assign(lparen + 1, static_cast<size_t>(rparen - lparen - 1));
    if (ticks) *ticks = utime <= UINT64_MAX - stime ? utime + stime : UINT64_MAX;
    return true;
  }

  static bool read_proc_stat(int32_t tid, std::string* comm, uint64_t* ticks) {
    char path[48];
    snprintf(path, sizeof path, "/proc/self/task/%d/stat", tid);
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    char buf[512];
    const ssize_t n = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (n <= 0) return false;
    buf[n] = '\0';
    return parse_proc_stat(buf, comm, ticks);
  }

  static bool proc_thread_alive(int32_t tid) {
    return tid > 0 && syscall(SYS_tgkill, getpid(), static_cast<pid_t>(tid), 0) == 0;
  }

  static bool any_thread_comm(int32_t tid, char (&comm)[64]) {
    if (tid <= 0) return false;
    char path[48];
    snprintf(path, sizeof path, "/proc/%d/stat", tid);
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    char buf[512];
    const ssize_t n = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (n <= 0) return false;
    buf[n] = '\0';
    std::string parsed;
    if (!parse_proc_stat(buf, &parsed, nullptr)) return false;
    snprintf(comm, sizeof comm, "%s", parsed.c_str());
    return true;
  }

  struct Seams {
    std::vector<int32_t> (*threads)() = nullptr;
    int64_t (*now)() = nullptr;
    int32_t (*self)() = nullptr;
    ThreadKind (*thread_kind)(int32_t tid) = nullptr;
    VgpuRole (*vgpu_role)(int32_t tid) = nullptr;
    bool (*thread_ticks)(int32_t tid, uint64_t* ticks) = nullptr;
    bool (*thread_alive)(int32_t tid) = nullptr;
    bool (*guest_comm)(int32_t tid, char (&comm)[64]) = nullptr;
    bool (*held_down)(int32_t tid) = nullptr;
    GuestWork::Read guest_runtime = nullptr;
    CreateSession create = nullptr;
    UpdateTarget update_target = nullptr;
    ReportActual report = nullptr;
    CloseSession close = nullptr;
    SetThreads set_threads = nullptr;
    MaxThreads max_threads = nullptr;
    NotifyWorkloadIncrease notify_workload_increase = nullptr;
    PreferredRate preferred_rate = nullptr;
  };

  explicit FrameHint(void (*say)(const char* fmt, ...), bool guest_work = true) : say_(say) {
    defaults();
    if (guest_work) seams_.guest_runtime = &GuestWork::runtime;
  }

  FrameHint(void (*say)(const char* fmt, ...), const Seams& seams, void* manager)
      : say_(say), seams_(seams), manager_(manager) {
    defaults();
    loaded_ = true;
  }

  void offer_threads(std::vector<Thread> threads) {
    if (threads.empty()) return;
    std::sort(threads.begin(), threads.end(), [](const Thread& a, const Thread& b) { return a.tid < b.tid; });
    std::unique_lock<std::mutex> hold(lock_, std::try_to_lock);
    if (!hold) return;
    pending_at_ = seams_.now();
    pending_.swap(threads);
  }

  bool needs_snapshot(int64_t actual_ns) {
    std::unique_lock<std::mutex> hold(lock_, std::try_to_lock);
    if (!hold || unsupported_) return false;
    const int64_t now = seams_.now();
    if (threads_at_ < 0 || now - threads_at_ < kThreadRefreshNs) return false;
    if (pending_at_ > threads_at_ && now - pending_at_ <= 500000000) return false;
    if (snapshot_requested_at_ >= 0 && now - snapshot_requested_at_ < kThreadRefreshNs) return false;
    const int64_t gap = last_report_at_ < 0 ? 0 : now - last_report_at_;
    const bool active_or_resumed =
        gap > 0 && (active_interval(gap) || gap > kIdleGapNs || busy_frame(gap, actual_ns));
    if (sparse_since_ >= 0 && !active_or_resumed) return false;
    snapshot_requested_at_ = now;
    return true;
  }

  void report(int64_t actual_ns, int64_t period_ns, bool drawn = true, bool placement_scans = false) {
    if (actual_ns <= 0 || period_ns <= 0 || actual_ns >= kSecondNs) return;
    std::lock_guard<std::mutex> hold(lock_);
    if (unsupported_ || !load()) return;
    const int64_t now = seams_.now();
    const int64_t effective_target = (period_ns * 3) / 4;
    initial_target_ns_ = effective_target;
    if (threads_at_ < 0 || now - threads_at_ >= kThreadRefreshNs) {
      if (!placement_scans || threads_at_ < 0)
        update_threads(now, seams_.threads(), nullptr);
      else if (pending_at_ > threads_at_ && now - pending_at_ <= 500000000) {
        if (seams_.thread_alive) {
          const int32_t self = seams_.self();
          pending_.erase(std::remove_if(pending_.begin(), pending_.end(),
                                        [&](const Thread& t) {
                                          return t.tid != self && !seams_.thread_alive(t.tid);
                                        }),
                         pending_.end());
        }
        std::vector<int32_t> ids;
        ids.reserve(pending_.size());
        for (const Thread& t : pending_) ids.push_back(t.tid);
        update_threads(now, std::move(ids), pending_.empty() ? nullptr : pending_.data());
      }
    }
    if (unsupported_) return;
    if (guests_changed_ || guests_at_ < 0 || now - guests_at_ >= kThreadRefreshNs) {
      update_guests(now);
      sync_guest_work();
      if (launch_tid_ && !std::binary_search(guest_tids_.begin(), guest_tids_.end(), launch_tid_)) {
        launch_tid_ = 0;
        launch_floor_until_ = 0;
      }
    }
    if (!session_ && !guest_session_) return;
    if (session_ && effective_target != target_ns_ && seams_.update_target(session_, effective_target) == 0)
      target_ns_ = effective_target;
    if (guest_session_ && effective_target != guest_target_ns_ &&
        seams_.update_target(guest_session_, effective_target) == 0)
      guest_target_ns_ = effective_target;
    int64_t reported_ns = actual_ns;
    const int64_t gap = last_report_at_ < 0 ? 0 : now - last_report_at_;
    const bool active = active_interval(gap);
    const bool resume = gap > kIdleGapNs ||
        (active && sparse_since_ >= 0 && last_report_at_ - sparse_since_ > kIdleGapNs);
    if (gap <= 0 || active || gap > kIdleGapNs || busy_frame(gap, actual_ns))
      sparse_since_ = -1;
    else if (sparse_since_ < 0)
      sparse_since_ = last_report_at_;
    if (resume) reported_ns = std::max(actual_ns, effective_target * 2);
    last_report_at_ = now;
    auto send = [&](void* session, int64_t duration) {
      if (!session) return 0;
      if (resume && seams_.notify_workload_increase)
        seams_.notify_workload_increase(session, true, true, "idroid-resume");
      return seams_.report(session, duration);
    };
    int64_t guest_ns = reported_ns;
    int64_t cpu = 0;
    if (guest_session_ && seams_.guest_runtime) {
      cpu = guest_work_.sample(now, period_ns, seams_.guest_runtime);
      if (drawn && !resume && cpu > 0) {
        guest_ns = std::max(guest_ns, cpu);
        ++guest_samples_;
        guest_cpu_ns_ += cpu;
        if (cpu > reported_ns) ++guest_bounds_;
      }
    }
    if (guest_session_ && launch_floor_until_ > 0) {
      if (now >= launch_floor_until_ || (drawn && cpu > 0 && guest_work_.active_id() == launch_tid_)) {
        launch_floor_until_ = 0;
        launch_tid_ = 0;
      } else {
        guest_ns = std::max(guest_ns, effective_target * 2);
      }
    }
    send(session_, reported_ns);
    if (send(guest_session_, guest_ns) && seams_.guest_runtime) ++guest_errors_;
    note(now, actual_ns, drawn);
  }

  void add_guest(int32_t tid, bool compositor = false, bool launch = false) {
    char comm[64] = {};
    std::lock_guard<std::mutex> hold(lock_);
    if (!seams_.guest_comm(tid, comm)) return;
    for (auto it = guests_.begin(); it != guests_.end(); ++it) {
      if (it->tid != tid) continue;
      if (it->comm == comm && (it->compositor || !compositor)) return;
      if (seams_.guest_runtime) guest_work_.forget(tid);
      guests_.erase(it);
      break;
    }
    guests_.push_back({tid, comm, compositor});
    if (guests_.size() > kMaxGuests) prune_guests();
    if (guests_.size() > kMaxGuests) {
      int32_t newest_shell = -1;
      for (auto it = guests_.rbegin(); it != guests_.rend(); ++it) {
        if (!it->compositor && is_shell_guest(it->comm)) {
          newest_shell = it->tid;
          break;
        }
      }
      auto app = std::find_if(guests_.begin(), guests_.end(), [newest_shell](const Guest& guest) {
        return !guest.compositor && guest.tid != newest_shell;
      });
      if (app == guests_.end())
        app = std::find_if(guests_.begin(), guests_.end(), [](const Guest& guest) { return !guest.compositor; });
      guests_.erase(app != guests_.end() ? app : guests_.begin());
    }
    guests_changed_ = true;

    if (!launch || compositor || unsupported_ || threads_at_ < 0 || !manager_ || is_shell_guest(comm)) return;
    const int64_t now = seams_.now();
    update_guests(now);
    sync_guest_work();
    if (!guest_session_ || !std::binary_search(guest_tids_.begin(), guest_tids_.end(), tid)) return;
    if (seams_.guest_runtime) guest_work_.prioritize(tid, now, seams_.guest_runtime);
    if (last_launch_boost_at_ >= 0 && now >= last_launch_boost_at_ &&
        now - last_launch_boost_at_ < kLaunchBoostCooldownNs)
      return;
    last_launch_boost_at_ = now;
    launch_tid_ = tid;
    launch_floor_until_ = now + kLaunchFloorNs;
    const int64_t boost_target = guest_target_ns_     ? guest_target_ns_
                                 : target_ns_         ? target_ns_
                                 : initial_target_ns_ ? initial_target_ns_
                                                      : kSecondNs / 60;
    const int64_t boost_ns = boost_target * 2;
    if (seams_.notify_workload_increase) {
      seams_.notify_workload_increase(guest_session_, true, true, "idroid-launch");
      if (session_) seams_.notify_workload_increase(session_, true, true, "idroid-launch");
    }
    if (seams_.report(guest_session_, boost_ns) && seams_.guest_runtime) ++guest_errors_;
  }

  struct SchedAttr {
    uint32_t size, policy;
    uint64_t flags;
    int32_t nice;
    uint32_t priority;
    uint64_t runtime, deadline, period;
    uint32_t util_min, util_max;
  };

  static bool thread_held_down(int32_t tid) {
    SchedAttr attr = {};
    return syscall(SYS_sched_getattr, tid, &attr, sizeof attr, 0) == 0 && attr.util_max > 0 &&
           attr.util_max < 512;
  }

 private:
  static constexpr int64_t kSecondNs = 1000000000;
  static constexpr int64_t kThreadRefreshNs = 2 * kSecondNs;
  static constexpr int64_t kIdleGapNs = 250000000;
  static constexpr int64_t kLaunchBoostCooldownNs = 100000000;
  static constexpr int64_t kLaunchFloorNs = 100000000;
  static constexpr size_t kTimes = 256;
  static constexpr size_t kMaxSessionThreads = 31;
  static constexpr size_t kMaxGuests = 128;
  static constexpr uint64_t kPromoteTickDelta = 2;
  static constexpr uint64_t kRetainTickDelta = 1;

  static bool matches_worker(const char* comm, const char* prefix, size_t length) {
    return strncmp(comm, prefix, length) == 0 &&
           (comm[length] == '-' || comm[length] == '\n' || comm[length] == '\0');
  }

  static bool matches_indexed(const char* comm, const char* prefix, size_t length) {
    if (strncmp(comm, prefix, length) != 0) return false;
    const char* p = comm + length;
    if (*p < '0' || *p > '9') return false;
    while (*p >= '0' && *p <= '9') ++p;
    return *p == '\0' || *p == '\n';
  }

  void defaults() {
    const bool proc_threads = !seams_.thread_kind;
    const bool live_proc_threads = !seams_.threads && proc_threads;
    if (!seams_.threads) seams_.threads = &FrameHint::process_threads;
    if (!seams_.now) seams_.now = &FrameHint::now_ns;
    if (!seams_.self) seams_.self = &FrameHint::self_tid;
    if (!seams_.thread_kind) seams_.thread_kind = &FrameHint::thread_kind;
    if (proc_threads && !seams_.vgpu_role) seams_.vgpu_role = &FrameHint::proc_vgpu_role;
    if (proc_threads && !seams_.thread_ticks) seams_.thread_ticks = &FrameHint::proc_thread_ticks;
    if (live_proc_threads && !seams_.thread_alive) seams_.thread_alive = &FrameHint::proc_thread_alive;
    if (!seams_.guest_comm) seams_.guest_comm = &FrameHint::any_thread_comm;
    if (!seams_.held_down) seams_.held_down = &FrameHint::thread_held_down;
  }

  static int64_t now_ns() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * kSecondNs + ts.tv_nsec;
  }

  static int32_t self_tid() { return static_cast<int32_t>(syscall(SYS_gettid)); }

  static bool thread_comm(int32_t tid, char (&comm)[64]) {
    char path[48];
    snprintf(path, sizeof path, "/proc/self/task/%d/comm", tid);
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    const ssize_t n = read(fd, comm, sizeof comm - 1);
    const int err = n < 0 ? errno : (n == 0 ? ESRCH : 0);
    close(fd);
    if (n <= 0) {
      errno = err;
      return false;
    }
    return true;
  }

  static ThreadKind thread_kind(int32_t tid) {
    char comm[64] = {};
    if (!thread_comm(tid, comm)) return ThreadKind::kHost;
    return classify_comm(comm);
  }

  static VgpuRole proc_vgpu_role(int32_t tid) {
    char comm[64] = {};
    return thread_comm(tid, comm) ? classify_vgpu_role(comm) : VgpuRole::kOther;
  }

  static bool proc_thread_ticks(int32_t tid, uint64_t* ticks) {
    return read_proc_stat(tid, nullptr, ticks);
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
    seams_.preferred_rate =
        reinterpret_cast<PreferredRate>(dlsym(lib, "APerformanceHint_getPreferredUpdateRateNanos"));
    seams_.max_threads =
        reinterpret_cast<MaxThreads>(dlsym(lib, "APerformanceHint_getMaxGraphicsPipelineThreadsCount"));
    seams_.notify_workload_increase = reinterpret_cast<NotifyWorkloadIncrease>(
        dlsym(lib, "APerformanceHint_notifyWorkloadIncrease"));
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

  struct ClassifiedThread {
    int32_t tid = 0;
    ThreadKind kind = ThreadKind::kHost;
    VgpuRole role = VgpuRole::kOther;
    uint64_t tick_delta = 0;
    bool is_self = false;
    bool fresh_vgpu = false;
  };

  std::vector<ClassifiedThread> classify_eligible(
      const std::vector<int32_t>& source, const std::vector<int32_t>& prev_all,
      const Thread* snapshot, std::unordered_map<int32_t, uint64_t>* next_ticks, bool* saw_ticks,
      bool* tick_source) const {
    if (next_ticks) next_ticks->clear();
    if (saw_ticks) *saw_ticks = false;
    const bool direct_proc_stat = !snapshot && seams_.thread_kind == &FrameHint::thread_kind &&
                                  seams_.vgpu_role == &FrameHint::proc_vgpu_role &&
                                  seams_.thread_ticks == &FrameHint::proc_thread_ticks;
    if (tick_source) *tick_source = direct_proc_stat || (!snapshot && seams_.thread_ticks != nullptr);
    std::vector<ClassifiedThread> eligible;
    eligible.reserve(source.size());
    const int32_t self = seams_.self();
    for (size_t i = 0; i < source.size(); ++i) {
      if (snapshot && snapshot[i].has_ticks && tick_source) *tick_source = true;
      const int32_t tid = source[i];
      if (tid == self) {
        eligible.push_back({tid, ThreadKind::kWindow, VgpuRole::kOther, 0, true, false});
        continue;
      }
      ThreadKind kind = ThreadKind::kHost;
      VgpuRole role = VgpuRole::kOther;
      uint64_t ticks = 0;
      bool has_ticks = false;
      auto from_comm = [&](const char* comm) {
        kind = classify_comm(comm);
        if (kind == ThreadKind::kVgpu) role = classify_vgpu_role(comm);
      };
      if (snapshot) {
        from_comm(snapshot[i].comm.c_str());
        if (kind == ThreadKind::kVgpu && snapshot[i].has_ticks) {
          ticks = snapshot[i].ticks;
          has_ticks = true;
        }
      } else if (direct_proc_stat) {
        std::string comm;
        char raw_comm[64] = {};
        if (read_proc_stat(tid, &comm, &ticks)) {
          from_comm(comm.c_str());
          has_ticks = (kind == ThreadKind::kVgpu);
        } else if (thread_comm(tid, raw_comm)) {
          from_comm(raw_comm);
        } else if ((errno == ENOENT || errno == ESRCH) && seams_.thread_alive &&
                   !seams_.thread_alive(tid)) {
          continue;
        }
      } else {
        kind = seams_.thread_kind(tid);
        if (kind == ThreadKind::kVgpu) {
          if (seams_.vgpu_role) role = seams_.vgpu_role(tid);
          has_ticks = seams_.thread_ticks && seams_.thread_ticks(tid, &ticks);
        }
      }
      if (kind == ThreadKind::kLibrary) continue;
      uint64_t delta = 0;
      const bool in_prev_all =
          !prev_all.empty() && std::find(prev_all.begin(), prev_all.end(), tid) != prev_all.end();
      bool fresh_vgpu = kind == ThreadKind::kVgpu && !prev_all.empty() && !in_prev_all;
      if (kind == ThreadKind::kVgpu && has_ticks) {
        if (saw_ticks) *saw_ticks = true;
        if (next_ticks) (*next_ticks)[tid] = ticks;
        if (has_tick_baseline_) {
          const auto it = vgpu_ticks_.find(tid);
          if (it != vgpu_ticks_.end()) {
            fresh_vgpu = ticks < it->second;
            delta = !fresh_vgpu ? ticks - it->second : ticks;
          } else if (!in_prev_all) {
            fresh_vgpu = true;
            delta = ticks;
          }
        }
      } else if (kind == ThreadKind::kVgpu && next_ticks) {
        const auto it = vgpu_ticks_.find(tid);
        if (it != vgpu_ticks_.end()) (*next_ticks)[tid] = it->second;
      }
      eligible.push_back({tid, kind, role, delta, false, fresh_vgpu});
    }
    return eligible;
  }

  static std::vector<int32_t> extract_tids(const std::vector<ClassifiedThread>& classified) {
    std::vector<int32_t> tids;
    tids.reserve(classified.size());
    for (const ClassifiedThread& entry : classified) tids.push_back(entry.tid);
    return tids;
  }

  std::vector<int32_t> preferred(const std::vector<ClassifiedThread>& classified) const {
    struct VgpuCandidate {
      int32_t tid;
      VgpuRole role;
      uint64_t tick_delta;
      bool held, active, fresh;
    };
    std::vector<int32_t> held_window, fresh_window, held_frame, fresh_frame, held_host, fresh_host;
    std::vector<VgpuCandidate> vgpu;
    std::vector<int32_t> chosen;
    for (const ClassifiedThread& entry : classified) {
      if (entry.is_self) {
        chosen.push_back(entry.tid);
        continue;
      }
      const bool held = std::binary_search(tids_.begin(), tids_.end(), entry.tid);
      std::vector<int32_t>* list = nullptr;
      switch (entry.kind) {
        case ThreadKind::kWindow:
          list = held ? &held_window : &fresh_window;
          break;
        case ThreadKind::kFrame:
          list = held ? &held_frame : &fresh_frame;
          break;
        case ThreadKind::kVgpu:
          vgpu.push_back({entry.tid, entry.role, entry.tick_delta, held,
                          entry.tick_delta >= (held ? kRetainTickDelta : kPromoteTickDelta),
                          entry.fresh_vgpu});
          continue;
        case ThreadKind::kLibrary:
          continue;
        case ThreadKind::kHost:
          list = held ? &held_host : &fresh_host;
          break;
      }
      list->push_back(entry.tid);
    }
    std::sort(vgpu.begin(), vgpu.end(), [](const VgpuCandidate& a, const VgpuCandidate& b) {
      const auto band = [](const VgpuCandidate& c) {
        const bool fg = (c.role == VgpuRole::kControl || c.role == VgpuRole::kLane);
        if (c.active) return 0;
        if (c.held && fg) return 1;
        if (c.fresh && fg) return 2;
        if (c.held && c.role != VgpuRole::kQueue && c.role != VgpuRole::kClient) return 3;
        if (c.fresh && c.role != VgpuRole::kQueue && c.role != VgpuRole::kClient) return 4;
        if (c.held) return 5;
        return 6;
      };
      const int ba = band(a), bb = band(b);
      if (ba != bb) return ba < bb;
      if (ba == 0 && a.tick_delta != b.tick_delta) return a.tick_delta > b.tick_delta;
      if (a.role != b.role) return a.role < b.role;
      if (a.held != b.held) return a.held > b.held;
      return a.tid < b.tid;
    });
    for (const auto* list : {&held_window, &fresh_window, &held_frame, &fresh_frame})
      chosen.insert(chosen.end(), list->begin(), list->end());
    for (const VgpuCandidate& c : vgpu) chosen.push_back(c.tid);
    for (const auto* list : {&held_host, &fresh_host})
      chosen.insert(chosen.end(), list->begin(), list->end());
    return chosen;
  }

  bool try_threads(const std::vector<int32_t>& want, size_t count) {
    count = std::min(count, want.size());
    if (count == 0) return false;
    if (session_) {
      if (seams_.set_threads(session_, want.data(), count) != 0) return false;
    } else {
      const int64_t create_target =
          target_ns_ ? target_ns_ : (initial_target_ns_ ? initial_target_ns_ : kSecondNs / 60);
      session_ = seams_.create(manager_, want.data(), count, create_target);
      if (!session_) return false;
    }
    tids_.assign(want.begin(), want.begin() + count);
    std::sort(tids_.begin(), tids_.end());
    refused_ = false;
    if (count < want.size()) say_("the frame hint: the session takes %zu of the %zu threads", count, want.size());
    return true;
  }

  bool matches_current_session(const std::vector<int32_t>& eligible) const {
    if (!session_) return false;
    std::vector<int32_t> sorted = eligible;
    std::sort(sorted.begin(), sorted.end());
    return sorted == tids_;
  }

  void update_threads(int64_t now, std::vector<int32_t> all, const Thread* snapshot) {
    threads_at_ = now;
    if (all.empty()) return;
    const int32_t self = seams_.self();
    const bool new_reporter = self != reporter_;
    reporter_ = self;
    const bool same_tids = (all == all_);
    const bool reporter_handoff =
        same_tids && session_ && new_reporter && seams_.set_threads &&
        !std::binary_search(tids_.begin(), tids_.end(), self) &&
        std::binary_search(all.begin(), all.end(), self);
    const bool track_ticks = same_tids && session_ && (snapshot || seams_.thread_ticks);
    if (same_tids && !reporter_handoff && !track_ticks) return;
    const std::vector<int32_t> prev_all = all_;
    if (!same_tids) all_ = std::move(all);

    std::unordered_map<int32_t, uint64_t> next_ticks;
    bool saw_ticks = false, has_tick_source = false;
    std::vector<ClassifiedThread> classified =
        classify_eligible(all_, prev_all, snapshot, &next_ticks, &saw_ticks, &has_tick_source);
    struct CommitTicks {
      FrameHint* self;
      std::unordered_map<int32_t, uint64_t>* next;
      bool *saw, *tick_source;
      ~CommitTicks() {
        if (*saw) self->has_tick_baseline_ = true;
        if (*saw || (self->has_tick_baseline_ && *tick_source)) self->vgpu_ticks_ = std::move(*next);
      }
    } commit_ticks{this, &next_ticks, &saw_ticks, &has_tick_source};

    if (classified.empty()) return;
    std::vector<int32_t> eligible = extract_tids(classified);
    if (matches_current_session(eligible)) return;
    size_t n = 0;
    std::vector<int32_t> ranked;
    if (same_tids) {
      std::vector<int32_t> promoted_vgpu;
      if (reporter_handoff) {
        if (eligible.size() < tids_.size()) return;
      } else {
        if (eligible.size() <= tids_.size()) return;
        for (const ClassifiedThread& e : classified) {
          if (e.kind != ThreadKind::kVgpu || std::binary_search(tids_.begin(), tids_.end(), e.tid))
            continue;
          if (e.tick_delta >= kPromoteTickDelta ||
              (e.fresh_vgpu && e.role != VgpuRole::kQueue && e.role != VgpuRole::kClient))
            promoted_vgpu.push_back(e.tid);
        }
        if (promoted_vgpu.empty()) return;
      }
      ranked = preferred(classified);
      n = std::min(tids_.size(), ranked.size());
      if (reporter_handoff) {
        if (matches_current_session({ranked.begin(), ranked.begin() + static_cast<std::ptrdiff_t>(n)}))
          return;
      } else {
        std::sort(promoted_vgpu.begin(), promoted_vgpu.end());
        const bool enters_cap = std::any_of(
            ranked.begin(), ranked.begin() + static_cast<std::ptrdiff_t>(n), [&](int32_t tid) {
              return std::binary_search(promoted_vgpu.begin(), promoted_vgpu.end(), tid);
            });
        if (!enters_cap) return;
      }
    } else if (session_ && eligible.size() > kMaxSessionThreads && tids_.size() == kMaxSessionThreads) {
      auto selected = preferred(classified);
      selected.resize(kMaxSessionThreads);
      if (matches_current_session(selected)) return;
    }
    if (session_ && !seams_.set_threads) {
      seams_.close(session_);
      session_ = nullptr;
    }

    auto try_initial = [&](const std::vector<ClassifiedThread>& src_classified,
                           const std::vector<int32_t>& src, std::vector<int32_t>& ranked,
                           size_t& n) -> bool {
      ranked.clear();
      if (src.size() > kMaxSessionThreads) {
        ranked = preferred(src_classified);
        n = std::min(ranked.size(), kMaxSessionThreads);
        return try_threads(ranked, n);
      }
      n = src.size();
      return try_threads(src, n);
    };

    if (same_tids ? try_threads(ranked, n) : try_initial(classified, eligible, ranked, n)) return;

    auto fresh = seams_.threads();
    if (!fresh.empty() && fresh != all_) {
      all_ = std::move(fresh);
      classified = classify_eligible(all_, prev_all, nullptr, &next_ticks, &saw_ticks, &has_tick_source);
      if (classified.empty()) return;
      eligible = extract_tids(classified);
      if (matches_current_session(eligible)) return;
      if (try_initial(classified, eligible, ranked, n)) return;
    } else if (same_tids && session_) {
      refused(n);
      return;
    }

    const size_t first = n;
    if (n > 1) {
      if (ranked.empty()) ranked = preferred(classified);
      if (!ranked.empty()) {
        n = std::min(n, ranked.size());
        const size_t cap = platform_limit();
        while (n > 1) {
          n = cap && cap < n ? cap : (n + 1) / 2;
          if (try_threads(ranked, std::min(n, ranked.size()))) return;
        }
      }
    }
    if (!session_) tids_.clear();
    if (!session_ && hal_unsupported()) return;
    refused(first);
  }

  bool hal_unsupported() {
    if (!seams_.preferred_rate || !manager_) return false;
    const int64_t rate = seams_.preferred_rate(manager_);
    if (rate >= 0) return false;
    unsupported_ = true;
    tids_.clear();
    say_("the frame hint: the power HAL has no hint sessions (preferred rate %lld); none is asked for again",
         static_cast<long long>(rate));
    return true;
  }

  void prune_guests() {
    for (auto it = guests_.begin(); it != guests_.end();) {
      char comm[64] = {};
      if (!seams_.guest_comm(it->tid, comm) || it->comm != comm)
        it = guests_.erase(it);
      else
        ++it;
    }
  }

  static bool is_shell_guest(const std::string& comm) {
    return comm == "SpringBoard" || comm == "SpringBoard\n" ||
           comm == "PineBoard" || comm == "PineBoard\n";
  }

  std::vector<int32_t> ranked_guests(int64_t now) const {
    std::vector<int32_t> ranked;
    ranked.reserve(guests_.size());
    for (auto it = guests_.rbegin(); it != guests_.rend(); ++it)
      if (it->compositor) ranked.push_back(it->tid);
    int32_t shell_tid = -1;
    for (auto it = guests_.rbegin(); it != guests_.rend(); ++it) {
      if (!it->compositor && is_shell_guest(it->comm)) {
        shell_tid = it->tid;
        ranked.push_back(it->tid);
        break;
      }
    }
    const size_t first_app = ranked.size();
    for (auto it = guests_.rbegin(); it != guests_.rend(); ++it)
      if (!it->compositor && it->tid != shell_tid) ranked.push_back(it->tid);

    if (ranked.size() > kMaxSessionThreads && first_app + 1 < kMaxSessionThreads) {
      if (const int32_t busy = guest_work_.busy_id(now)) {
        auto end = ranked.begin() + kMaxSessionThreads;
        auto it = std::find(end, ranked.end(), busy);
        if (it != ranked.end()) std::rotate(end - 1, it, it + 1);
      }
    }
    return ranked;
  }

  bool try_guests(const std::vector<int32_t>& ranked, size_t count) {
    std::vector<int32_t> take(ranked.begin(), ranked.begin() + static_cast<std::ptrdiff_t>(count));
    std::sort(take.begin(), take.end());
    if (guest_session_ && take == guest_tids_) return true;
    if (guest_session_ && seams_.set_threads) {
      if (seams_.set_threads(guest_session_, take.data(), take.size()) != 0) return false;
    } else {
      const int64_t target = guest_target_ns_     ? guest_target_ns_
                             : target_ns_         ? target_ns_
                             : initial_target_ns_ ? initial_target_ns_
                                                  : kSecondNs / 60;
      void* session = seams_.create(manager_, take.data(), take.size(), target);
      if (!session) return false;
      if (guest_session_) seams_.close(guest_session_);
      guest_session_ = session;
      guest_target_ns_ = guest_target_ns_ ? guest_target_ns_ : target_ns_;
    }
    guest_tids_ = std::move(take);
    guest_refused_ = false;
    if (count < ranked.size())
      say_("the frame hint: a session of %zu of iOS's %zu threads", count, ranked.size());
    else
      say_("the frame hint: a session of iOS's %zu threads", count);
    return true;
  }

  void sync_guest_work() {
    if (!seams_.guest_runtime) return;
    std::vector<int32_t> apps;
    for (const auto& g : guests_)
      if (!g.compositor && !is_shell_guest(g.comm) &&
          std::binary_search(guest_tids_.begin(), guest_tids_.end(), g.tid))
        apps.push_back(g.tid);
    guest_work_.members(apps);
  }

  bool guests_held_down(int64_t now) {
    std::unordered_map<int32_t, int64_t> since;
    bool lasting = false;
    for (int32_t tid : guest_tids_) {
      if (!seams_.held_down(tid)) continue;
      const auto before = held_down_since_.find(tid);
      const int64_t at = before == held_down_since_.end() ? now : before->second;
      since.emplace(tid, at);
      lasting |= now - at >= kThreadRefreshNs;
    }
    held_down_since_ = std::move(since);
    return lasting;
  }

  void close_guest_session() {
    if (guest_session_) seams_.close(guest_session_);
    guest_session_ = nullptr;
    guest_target_ns_ = 0;
    guest_tids_.clear();
  }

  void update_guests(int64_t now) {
    guests_changed_ = false;
    guests_at_ = now;
    if (guests_given_up_) return;
    if (guests_held_down(now)) {
      guests_given_up_ = true;
      close_guest_session();
      say_("the frame hint: the service holds iOS's threads down: no session of them from now on");
      return;
    }
    prune_guests();
    std::vector<int32_t> ranked = ranked_guests(now);
    if (ranked == guest_asked_) return;
    guest_asked_ = ranked;
    if (ranked.empty()) return close_guest_session();
    size_t n = std::min(ranked.size(), kMaxSessionThreads);
    if (try_guests(ranked, n)) return;

    prune_guests();
    std::vector<int32_t> fresh = ranked_guests(now);
    if (fresh != ranked) {
      const size_t fresh_n = std::min(fresh.size(), kMaxSessionThreads);
      const bool prefix_changed =
          fresh_n != n ||
          !std::equal(fresh.begin(), fresh.begin() + static_cast<std::ptrdiff_t>(fresh_n),
                      ranked.begin());
      ranked = std::move(fresh);
      guest_asked_ = ranked;
      if (ranked.empty()) return close_guest_session();
      n = fresh_n;
      if (prefix_changed && try_guests(ranked, n)) return;
    }

    const size_t first = n;
    const size_t cap = platform_limit();
    while (n > 1) {
      n = cap && cap < n ? cap : (n + 1) / 2;
      if (try_guests(ranked, n)) return;
    }
    if (!guest_refused_) say_("the frame hint: iOS's %zu threads were refused", first);
    guest_refused_ = true;
  }

  void refused(size_t asked) {
    if (refused_) return;
    refused_ = true;
    say_("the frame hint: the session of %zu threads was refused", asked);
  }

  void note(int64_t now, int64_t actual_ns, bool drawn) {
    if (drawn) {
      if (times_.size() < kTimes) times_.push_back(actual_ns);
    } else {
      ++timed_out_;
    }
    if (!since_) since_ = now;
    if (now - since_ < kSecondNs) return;
    const double seconds = (now - since_) / 1e9;
    if (!times_.empty()) {
      std::sort(times_.begin(), times_.end());
      say_("the frame hint: %zu frames in %.2f s took %.1f ms from swap to picture at the median (longest %.1f) "
           "against %.2f ms; %zu threads",
           times_.size(), seconds, times_[times_.size() / 2] / 1e6, times_.back() / 1e6,
           target_ns_ / 1e6, tids_.size() + guest_tids_.size());
    } else {
      say_("the frame hint: 0 frames drawn in %.2f s against %.2f ms; %zu threads", seconds,
           target_ns_ / 1e6, tids_.size() + guest_tids_.size());
    }
    if (timed_out_)
      say_("the frame hint: %zu presents timed out waiting for the window's draw in %.2f s",
           timed_out_, seconds);
    if (guest_samples_ || guest_errors_) {
      say_("guest work: %u samples, %u above copy, %lld us mean CPU, %u errors",
           guest_samples_, guest_bounds_,
           static_cast<long long>(guest_samples_ ? guest_cpu_ns_ / guest_samples_ / 1000 : 0), guest_errors_);
      guest_cpu_ns_ = guest_samples_ = guest_bounds_ = guest_errors_ = 0;
    }
    times_.clear();
    timed_out_ = 0;
    since_ = now;
  }

  void (*say_)(const char* fmt, ...);
  std::mutex lock_;
  Seams seams_;
  bool loaded_ = false, refused_ = false;
  bool unsupported_ = false;
  void* manager_ = nullptr;
  void* session_ = nullptr;
  std::vector<int32_t> tids_;
  struct Guest {
    int32_t tid;
    std::string comm;
    bool compositor;
  };
  std::vector<Guest> guests_;
  bool guests_changed_ = false;
  int64_t guests_at_ = -1;
  std::unordered_map<int32_t, int64_t> held_down_since_;
  bool guests_given_up_ = false;
  void* guest_session_ = nullptr;
  std::vector<int32_t> guest_tids_;
  std::vector<int32_t> guest_asked_;
  int64_t guest_target_ns_ = 0;
  bool guest_refused_ = false;
  GuestWork guest_work_;
  int64_t guest_cpu_ns_ = 0;
  unsigned guest_samples_ = 0, guest_bounds_ = 0, guest_errors_ = 0;
  int64_t last_launch_boost_at_ = -1;
  int64_t launch_floor_until_ = 0;
  int32_t launch_tid_ = 0;
  std::vector<int32_t> all_;
  int32_t reporter_ = 0;
  std::vector<Thread> pending_;
  int64_t pending_at_ = -1;
  int64_t snapshot_requested_at_ = -1;
  int64_t threads_at_ = -1;
  int64_t last_report_at_ = -1;
  int64_t sparse_since_ = -1;
  int64_t initial_target_ns_ = 0;
  int64_t target_ns_ = 0;
  int64_t since_ = 0;
  std::vector<int64_t> times_;
  size_t timed_out_ = 0;
  std::unordered_map<int32_t, uint64_t> vgpu_ticks_;
  bool has_tick_baseline_ = false;
};
