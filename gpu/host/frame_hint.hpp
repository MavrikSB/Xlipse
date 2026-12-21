
// The host's part of each frame, timed against the panel's refresh for Android's performance
// hints (APerformanceHint, API 33).
//
// A frame of the compositor's crosses this process in stages: its command buffers, which the
// library takes from the guest, turns into Vulkan work and submits; their completion, which
// the guest's swap waits for; and the swap's present, whose surface the window draws. Each stage
// is short, and each runs on a thread of this process that wakes for it, on a CPU the kernel's
// governor keeps slow while each thread's load looks light. The compositor draws into two
// surfaces, and starts a frame only once the frame two before is off its surface: where the
// stages add up to more than a refresh, the next frame starts a refresh late.
//
// So this process keeps one hint session of its threads, the way a game's renderer does, and
// reports each present to it: for a frame the window drew, how long it took from the compositor's
// swap (ikernel's SwapEnd) to the window's picture of it; for a present whose wait timed out, the
// elapsed time until that timeout, which still tells ADPF that the frame stalled. Only confirmed
// draws enter the logged swap-to-picture times. The target is three quarters of the
// refresh period. After an idle gap the first report requests extra headroom (and notifies API
// 36+ PowerHAL of both CPU and GPU workload increases via APerformanceHint_notifyWorkloadIncrease),
// while the log keeps the measured time. A Pixel 11 Pro (PowerVR CXTP-48-1536) dragging its Home Screen
// at 120 Hz showed 83 to 93 frames a second
// with no session (--no-frame-hint) and 100 to 109 with one over this process's threads
// (**measured** 2026-12-11, docs/gpu/powervr.md); one over a single stage's threads did little,
// one of no thread of this process's (the GPU's headroom alone) nothing, and one over the
// compositor's threads in the guest no more than this one.
//
// This is an ordinary session. Try every thread first, even on devices that advertise a
// smaller limit for graphics pipeline sessions. Some devices refuse the full set (47 threads
// on a OnePlus CPH2651) but accept the advertised count (5). After a refusal, try that count if
// smaller, then halve down to one. Prefer the thread reporting the frame, then the window and
// core translation/display threads (`reims-vgpu.wind`, `m2v-submit`, `m2v-complete`,
// `gpu-service`, `display-link`), then frame-critical vGPU, display-reader, and GPU driver event
// threads (`rvg-control`, `rvg-refresh`, `rvg-ring0-*`, `rvg-queue-*`, `rvg-lane-*`,
// `rvg-helper`, `rvg-surfaces-*`, `ImageReader-*`, `mali-event-hand`), then the host's own
// threads, then the library's background workers (its shader compile pool and age timers): under
// a cap of five or six neither early-TID vGPU/driver threads nor workers displace core frame
// threads. Within `kVgpu`, sleeping daemon `rvg-queue-*` threads from boot can outnumber the
// remaining slots of a 31-thread session and carry lower TIDs than late foreground `rvg-lane-*`
// and `rvg-ring0-*` workers: rank active `kVgpu` threads (by `/proc/self/task/<tid>/stat`
// `utime + stime` delta, with hysteresis against single-tick rollover) ahead of held and freshly
// spawned `rvg-control`/`rvg-refresh`/`rvg-ring0-*` and `rvg-lane-*` workers, then held idle
// `kVgpu` members ahead of remaining unheld idle threads (with shared support, display-reader,
// and driver-event threads ahead of sleeping `rvg-queue-*` threads) so `setThreads` does not
// ping-pong when rendering pauses.
//
// iOS's own threads carry the frame too, and on a phone's slower cores they are most of its time:
// the compositor's render thread, and the main thread of the app the screen shows (SpringBoard
// drawing Home), whose layout of a page as it begins to move took 60 to 130 ms on a Pixel 9
// (Tensor G4), mostly on its middle cores at 0.6 to 2 GHz. ikernel names those threads
// (kernel/gpu_link.h's kFrameThread): the thread that gives the compositor's swaps, and the main
// thread of each process iOS spawned as an app, which XNU runs at user-interactive QoS. They go
// in a second session, so that they displace none of this process's, with the same target.
// An app can spend most of a refresh on its main thread before the compositor even swaps.
// For the guest session only, the CPU time of the busiest participating app main thread
// between reports bounds the reported work from below (guest_work.hpp). The original
// swap-to-picture reports alone (--no-guest-work-hint) already held SpringBoard's main
// thread and the thread that gives the swaps at a
// uclamp_min of about 700 while frames run long, where both had 0. Swipes across the Home
// Screen, App Library and Control Center on the Pixel 9's panel, held at 60 Hz, then showed a
// scroll's first frame 121 ms after the touch at the median against 142 ms, and missed 1.6% of
// refreshes while content moved against 2.7% (fifteen runs over five boots against eighteen
// over six, boots alternating; **measured** 2026-12-16).
//
// That session is kept as this process's is. iOS's threads are forgotten when they end (a name
// that changed is another thread's), and the session is asked for only when those that stand
// or their rank change, whatever came of asking the last time. Where the service takes fewer
// threads than stand, it gets the compositor's first, which every frame crosses and which is
// named only once, then the apps' from the one named last (a thread named an app's and then
// the compositor's goes before the apps from then on); a refusal is tried again with the
// advertised count if smaller, then halves down to one, for a session there is as for a first,
// and one refused all the way down leaves the session as it was.
//
// Never hand over more than 31 ids, however many threads there are: a refusal is recoverable,
// but one vendor's powerhal copies the ids into a 128-byte field (32 ids) without checking the
// count first, and a session of 45 overflowed it into a host kernel panic (#983), while MediaTek's
// powerhal (`mtkpower@impl`) checks `size >= 32` instead of `> 32` (rejecting 32 on create and
// silently dropping 32 on oneway `setThreads`). Over 31 the preferred order is tried truncated,
// and a refusal still falls back as below.
//
// Guest processes come and go with their threads. Scan at most once every two seconds and
// retry on a changed roster or a new reporter outside the accepted set. A refused handoff
// keeps the old session without retrying that reporter each scan. API 34 can update a live
// session with setThreads. API 33 needs a new session.
//
// Some phones' power HALs have no hint sessions at all. Their service reports a preferred
// update rate of -1 and refuses every session from every process, the foreground app's
// included (a Galaxy S21 Ultra, SM-G998B, Android 15: `dumpsys performance_hint` shows
// `HAL Support: false`; **measured** 2026-12-14). When a session is refused and that rate is
// negative, log the reason once and stop. The check runs only after even a single thread is
// refused. Do not scan threads again or ask for another session.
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

#include "guest_work.hpp"

class FrameHint {
  using GetManager = void* (*)();
  using CreateSession = void* (*)(void* manager, const int32_t* tids, size_t size, int64_t target_ns);
  using UpdateTarget = int (*)(void* session, int64_t target_ns);
  using ReportActual = int (*)(void* session, int64_t actual_ns);
  using CloseSession = void (*)(void* session);
  using SetThreads = int (*)(void* session, const pid_t* tids, size_t size);
  using MaxThreads = int (*)(void* manager);
  using MakeDuration = void* (*)();
  using SetDuration = void (*)(void*, int64_t);
  using ReportDuration = int (*)(void*, void*);
  using NotifyWorkloadIncrease = int (*)(void* session, bool cpu, bool gpu, const char* debug_name);
  using PreferredRate = int64_t (*)(void* manager);

 public:



  enum class ThreadKind { kWindow, kFrame, kVgpu, kHost, kLibrary };

  // Sub-roles within ThreadKind::kVgpu so foreground control/ring0, decoder lanes, and shared
  // support/display-reader/driver-event threads outrank sleeping boot-time per-client queues
  // under the 31-thread session cap.
  enum class VgpuRole : uint8_t { kControl, kLane, kOther, kQueue };

  static ThreadKind classify_comm(const char* comm) {
    const auto matches_worker = [comm](const char* prefix, size_t length) {
      return strncmp(comm, prefix, length) == 0 &&
             (comm[length] == '-' || comm[length] == '\n' || comm[length] == '\0');
    };
    if (strncmp(comm, "reims-vgpu.wind", 15) == 0) return ThreadKind::kWindow;
    if (strncmp(comm, "m2v-submit", 10) == 0 || strncmp(comm, "m2v-complete", 12) == 0 ||
        strncmp(comm, "gpu-service", 11) == 0 || strncmp(comm, "display-link", 12) == 0)
      return ThreadKind::kFrame;
    if (strncmp(comm, "rvg-control", 11) == 0 || strncmp(comm, "rvg-refresh", 11) == 0 ||
        strncmp(comm, "rvg-ring0-", 10) == 0 || matches_worker("rvg-queue", 9) ||
        matches_worker("rvg-lane", 8) || matches_worker("rvg-helper", 10) ||
        strncmp(comm, "rvg-surfaces-", 13) == 0)
      return ThreadKind::kVgpu;
    if (strncmp(comm, "reims-vgpu", 10) == 0 || strncmp(comm, "rvg-", 4) == 0)
      return ThreadKind::kLibrary;
    return ThreadKind::kHost;
  }

  struct Seams {
    std::vector<int32_t> (*threads)() = nullptr;
    int64_t (*now)() = nullptr;
    int32_t (*self)() = nullptr;
    ThreadKind (*thread_kind)(int32_t tid) = nullptr;
    bool (*guest_comm)(int32_t tid, char (&comm)[64]) = nullptr;
    GuestWork::Read guest_runtime = nullptr;  // empty for swap-to-picture reports alone
    CreateSession create = nullptr;
    UpdateTarget update_target = nullptr;
    ReportActual report = nullptr;
    CloseSession close = nullptr;
    SetThreads set_threads = nullptr;
    MaxThreads max_threads = nullptr;
    MakeDuration make_duration = nullptr;
    void (*release_duration)(void*) = nullptr;
    SetDuration set_start = nullptr, set_total = nullptr, set_cpu = nullptr, set_gpu = nullptr;
    ReportDuration report_duration = nullptr;
    NotifyWorkloadIncrease notify_workload_increase = nullptr;
    PreferredRate preferred_rate = nullptr;
  };

  // `say` writes a line of the host's log.
  explicit FrameHint(void (*say)(const char* fmt, ...), bool guest_work = true) : say_(say) {
    defaults();
    if (guest_work) seams_.guest_runtime = &GuestWork::runtime;
  }

  FrameHint(void (*say)(const char* fmt, ...), const Seams& seams, void* manager)
      : say_(say), seams_(seams), manager_(manager) {
    defaults();
    loaded_ = true;
  }




  void report(int64_t actual_ns, int64_t period_ns, int64_t start_ns = 0, int64_t cpu_ns = 0,
              int64_t gpu_ns = 0, bool drawn = true) {
    report_frame(actual_ns, period_ns, seams_.self(), 0, start_ns, cpu_ns, gpu_ns, drawn);
  }







  void report_later(int64_t actual_ns, int64_t period_ns) {
    if (actual_ns <= 0 || period_ns <= 0 || actual_ns >= kSecondNs) return;
    std::lock_guard<std::mutex> hold(lock_);
    if (unsupported_ || !load()) return;
    const int64_t now = seams_.now();
    const int64_t effective_target = (period_ns * 3) / 4;
    // Record the panel-derived target before session creation so APerformanceHint_createSession
    // starts at the real refresh target (e.g. 6.25 ms at 120 Hz) rather than locking at 16.67 ms
    // on Android PowerHAL implementations that anchor session target on create.
    initial_target_ns_ = effective_target;
    if (threads_at_ < 0 || now - threads_at_ >= kThreadRefreshNs) {
      // Start with a live scan. After idle, keep reporting on the old session
      // until a new placement scan arrives instead of walking /proc at resume.
      if (!placement_scans || threads_at_ < 0)
        update_threads(now, seams_.threads(), nullptr);
      else if (pending_at_ > threads_at_ && now - pending_at_ <= 500000000) {
        std::vector<int32_t> ids;
        ids.reserve(pending_.size());
        for (const Thread& t : pending_) ids.push_back(t.tid);
        update_threads(now, std::move(ids), pending_.data());
      }
    }
    if (unsupported_) return;
    // iOS's threads keep a clock of their own: this process's, once due, can wait frames on end
    // for a placement scan's snapshot, and theirs are not read again at each of those frames.
    if (guests_changed_ || guests_at_ < 0 || now - guests_at_ >= kThreadRefreshNs) {
      update_guests(now);
      if (seams_.guest_runtime) {
        std::vector<int32_t> apps;
        for (const auto& g : guests_)
          if (!g.compositor && !is_shell_guest(g.comm) &&
              std::binary_search(guest_tids_.begin(), guest_tids_.end(), g.tid))
            apps.push_back(g.tid);
        guest_work_.members(apps);
      }
    }
    if (!session_ && !guest_session_) return;
    if (session_ && effective_target != target_ns_ && seams_.update_target(session_, effective_target) == 0)
      target_ns_ = effective_target;
    if (guest_session_ && effective_target != guest_target_ns_ &&
        seams_.update_target(guest_session_, effective_target) == 0)
      guest_target_ns_ = effective_target;
    int64_t reported_ns = actual_ns;
    // The Home Screen can keep sending small updates at 10 Hz. No single gap
    // reaches the idle threshold there. Request headroom once when the cadence
    // picks up, never for the idle updates themselves. A slow frame that spent
    // most of the interval drawing is still work, so it breaks the idle run.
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
    if (guest_session_ && seams_.guest_runtime) {
      const int64_t cpu = guest_work_.sample(now, period_ns, seams_.guest_runtime);
      if (drawn && !resume && cpu > 0) {
        guest_ns = std::max(guest_ns, cpu);
        ++guest_samples_;
        guest_cpu_ns_ += cpu;
        if (cpu > reported_ns) ++guest_bounds_;
      }
    }
    send(session_, reported_ns);
    if (send(guest_session_, guest_ns) && seams_.guest_runtime) ++guest_errors_;
    note(now, actual_ns, drawn);
  }

  void add_guest(int32_t tid, bool compositor = false) {
    char comm[64] = {};
    std::lock_guard<std::mutex> hold(lock_);
    if (!seams_.guest_comm || !seams_.guest_comm(tid, comm)) return;
    for (auto it = guests_.begin(); it != guests_.end(); ++it) {
      if (it->tid != tid) continue;
      if (it->comm == comm && (it->compositor || !compositor)) return;  // nothing new
      if (seams_.guest_runtime) guest_work_.forget(tid);
      guests_.erase(it);
      break;
    }
    guests_.push_back({tid, comm, compositor});
    if (guests_.size() > kMaxGuests) prune_guests();
    if (guests_.size() > kMaxGuests) {
      auto app = std::find_if(guests_.begin(), guests_.end(), [](const Guest& guest) { return !guest.compositor; });
      guests_.erase(app != guests_.end() ? app : guests_.begin());
    }
    guests_changed_ = true;
  }

 private:
  static constexpr int64_t kSecondNs = 1000000000;
  static constexpr int64_t kThreadRefreshNs = 2 * kSecondNs;
  static constexpr int64_t kIdleGapNs = 250000000;
  static constexpr size_t kTimes = 256;  // the frames of a second the summary's median is of
  // The most ids a session is ever handed (see the header): below MediaTek's `>= 32` check and
  // within the 128-byte (32-id) vendor field.
  static constexpr size_t kMaxSessionThreads = 31;
  // The most of iOS's threads kept as named: more than a session takes, so that one left out
  // of it is still there to take once others end.
  static constexpr size_t kMaxGuests = 128;
  // Minimum /proc stat tick delta (utime + stime, 10 ms/tick at USER_HZ=100) over a refresh
  // window for a non-held kVgpu thread to displace a sleeping held peer, and the lower floor
  // that keeps an already-held active thread from dropping out on boundary jitter.
  static constexpr uint64_t kPromoteTickDelta = 2;
  static constexpr uint64_t kRetainTickDelta = 1;

  static constexpr size_t kMaxSessionThreads = 32;
  static constexpr size_t kMaxGuests = 128;




  void report_frame(int64_t actual_ns, int64_t period_ns, int32_t presenter, int32_t reporter,
                  int64_t start_ns = 0, int64_t cpu_ns = 0, int64_t gpu_ns = 0, bool drawn = true) {
    if (actual_ns <= 0 || period_ns <= 0 || actual_ns >= kSecondNs) return;
    std::lock_guard<std::mutex> hold(lock_);
    if (unsupported_ || !load()) return;
    const int64_t now = seams_.now();
    if (threads_at_ < 0 || now - threads_at_ >= kThreadRefreshNs) update_threads(now);
    if (guests_changed_ || guests_at_ < 0 || now - guests_at_ >= kThreadRefreshNs) update_guests(now);
    if (!session_ && !guest_session_) return;
    const int64_t effective_target = (period_ns * 3) / 4;
    if (session_ && effective_target != target_ns_ && seams_.update_target(session_, effective_target) == 0)
      target_ns_ = effective_target;
    if (guest_session_ && effective_target != guest_target_ns_ &&
        seams_.update_target(guest_session_, effective_target) == 0)
      guest_target_ns_ = effective_target;
    int64_t reported_ns = actual_ns;
    bool resume = false;
    if (last_report_at_ >= 0 && now - last_report_at_ > kIdleGapNs) {
      reported_ns = std::max(actual_ns, effective_target * 2);
      resume = true;
      if (session_ && seams_.notify_workload_increase)
        seams_.notify_workload_increase(session_, true, true, "idroid-resume");
    }
    last_report_at_ = now;
    if (session_ && (reported_ns != actual_ns || start_ns <= 0 || start_ns > now - actual_ns ||
        cpu_ns <= 0 || gpu_ns <= 0 || cpu_ns > actual_ns || gpu_ns > actual_ns ||
        !report_components(start_ns, actual_ns, cpu_ns, gpu_ns)))
      seams_.report(session_, reported_ns);
    if (guest_session_) {
      if (resume && seams_.notify_workload_increase)
        seams_.notify_workload_increase(guest_session_, true, true, "idroid-resume");
      seams_.report(guest_session_, reported_ns);
    }
    note(now, actual_ns, drawn);
  }

 private:
  bool report_components(int64_t start, int64_t total, int64_t cpu, int64_t gpu) {
    const auto& s = seams_;
    if (!s.make_duration || !s.release_duration || !s.set_start || !s.set_total ||
        !s.set_cpu || !s.set_gpu || !s.report_duration) return false;
    void* d = s.make_duration();
    if (!d) return false;
    s.set_start(d, start);
    s.set_total(d, total);
    s.set_cpu(d, cpu);
    s.set_gpu(d, gpu);
    int error = s.report_duration(session_, d);
    s.release_duration(d);
    if (error) return false;
    if (!components_++) say_("the frame hint: accepted CPU and GPU durations");
    return true;
  }

  void defaults() {
    if (!seams_.threads) seams_.threads = &FrameHint::process_threads;
    if (!seams_.now) seams_.now = &FrameHint::now_ns;
    if (!seams_.self) seams_.self = &FrameHint::self_tid;
    if (!seams_.thread_kind) seams_.thread_kind = &FrameHint::thread_kind;
    if (!seams_.guest_comm) seams_.guest_comm = &FrameHint::any_thread_comm;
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
    close(fd);
    return n > 0;
  }

  static bool any_thread_comm(int32_t tid, char (&comm)[64]) {
    char path[48];
    snprintf(path, sizeof path, "/proc/%d/comm", tid);
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    const ssize_t n = read(fd, comm, sizeof comm - 1);
    close(fd);
    return n > 0;
  }

  static ThreadKind thread_kind(int32_t tid) {
    char comm[64] = {};
    if (!thread_comm(tid, comm)) return ThreadKind::kHost;
    return classify_comm(comm);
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






  std::vector<int32_t> preferred() const {
    std::vector<int32_t> held_window, fresh_window, held_frame, fresh_frame, held_vgpu,
        fresh_vgpu, held_host, fresh_host, held_library, fresh_library;
    std::vector<int32_t> chosen;
    const int32_t self = seams_.self();
    for (int32_t tid : all_) {
      if (tid == self) {
        chosen.push_back(tid);
        continue;
      }
      const bool held = std::binary_search(tids_.begin(), tids_.end(), tid);
      std::vector<int32_t>* list = nullptr;
      switch (seams_.thread_kind(tid)) {
        case ThreadKind::kWindow:
          list = held ? &held_window : &fresh_window;
          break;
        case ThreadKind::kFrame:
          list = held ? &held_frame : &fresh_frame;
          break;
        case ThreadKind::kVgpu:
          list = held ? &held_vgpu : &fresh_vgpu;
          break;
        case ThreadKind::kLibrary:
          list = held ? &held_library : &fresh_library;
          break;
        case ThreadKind::kHost:
          list = held ? &held_host : &fresh_host;
          break;
      }
      list->push_back(tid);
    }
    for (const auto* list : {&held_window, &fresh_window, &held_frame, &fresh_frame, &held_vgpu,
                             &fresh_vgpu, &held_host, &fresh_host, &held_library, &fresh_library})
      chosen.insert(chosen.end(), list->begin(), list->end());
    return chosen;
  }

  bool try_threads(const std::vector<int32_t>& want, size_t count) {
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
    scratch_ranked_.clear();
    if (n > kMaxSessionThreads) {
      scratch_ranked_ = preferred();
      n = kMaxSessionThreads;
      if (try_threads(scratch_ranked_, n)) return;
    } else if (try_threads(all_, n)) return;
    const size_t first = n;
    if (n > 1) {
      if (scratch_ranked_.empty()) scratch_ranked_ = preferred();
      const size_t cap = platform_limit();
      while (n > 1) {
        n = cap && cap < n ? cap : (n + 1) / 2;
        if (try_threads(scratch_ranked_, n)) return;
      }
    }
    if (!session_) tids_.clear();
    if (!session_ && hal_unsupported()) return;
    refused(first);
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

  // Whether a guest thread name matches SpringBoard (with or without /proc's trailing newline).
  static bool is_shell_guest(const std::string& comm) {
    return comm == "SpringBoard" || comm == "SpringBoard\n";
  }

  // The order the guest's session takes iOS's threads in where it takes fewer than all: the
  // compositor's, which every frame crosses; then at most one SpringBoard main thread (the
  // newest), which drives Dynamic Island, Home Screen and the app switcher; then all remaining
  // app threads from the one named last. Capping shell priority at one slot keeps at least 29 of
  // the 31 ADPF slots available to other apps.
  std::vector<int32_t> ranked_guests() const {
    std::vector<int32_t> ranked;
    ranked.reserve(guests_.size());
    for (bool compositor : {true, false})
      for (auto it = guests_.rbegin(); it != guests_.rend(); ++it)
        if (it->compositor == compositor) ranked.push_back(it->tid);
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

  void update_guests(int64_t now) {
    guests_changed_ = false;
    guests_at_ = now;
    prune_guests();
    const std::vector<int32_t> ranked = ranked_guests();
    if (ranked == guest_asked_) return;
    guest_asked_ = ranked;
    if (ranked.empty()) {
      if (guest_session_) seams_.close(guest_session_);
      guest_session_ = nullptr;
      guest_tids_.clear();
      return;
    }
    size_t n = std::min(ranked.size(), kMaxSessionThreads);
    const size_t first = n;
    const size_t cap = platform_limit();
    while (!try_guests(ranked, n)) {
      if (n <= 1) {
        if (!guest_refused_) say_("the frame hint: iOS's %zu threads were refused", first);
        guest_refused_ = true;
        return;
      }
      n = cap && cap < n ? cap : (n + 1) / 2;
    }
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
  void* guest_session_ = nullptr;
  std::vector<int32_t> guest_tids_;
  std::vector<int32_t> guest_asked_;
  int64_t guest_target_ns_ = 0;
  bool guest_refused_ = false;
  GuestWork guest_work_;
  int64_t guest_cpu_ns_ = 0;
  unsigned guest_samples_ = 0, guest_bounds_ = 0, guest_errors_ = 0;
  std::vector<int32_t> all_;   // this process's, as last read
  int32_t reporter_ = 0;  // last reporter observed at the normal scan interval
  std::vector<Thread> pending_;
  int64_t pending_at_ = -1;
  int64_t threads_at_ = -1;     // when they were last read
  int64_t last_report_at_ = -1;
  int64_t sparse_since_ = -1;
  int64_t initial_target_ns_ = 0;
  int64_t target_ns_ = 0;
  uint64_t components_ = 0;
  int64_t since_ = 0;
  std::vector<int64_t> times_;
  std::vector<int32_t> scratch_held_window_, scratch_fresh_window_, scratch_held_frame_, scratch_fresh_frame_,
      scratch_held_host_, scratch_fresh_host_, scratch_held_library_, scratch_fresh_library_, scratch_ranked_;
  std::mutex later_lock_;
  std::condition_variable later_changed_;
  int64_t later_actual_ = 0, later_period_ = 0;
  int32_t later_presenter_ = 0;
  bool later_pending_ = false;
  size_t timed_out_ = 0;
};
