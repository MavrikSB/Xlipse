





























#pragma once
#include "frame_hint.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>


struct GpuPolicy {
  long max_khz = 0;
  std::vector<int> cpus;
};



struct GpuPlan {
  bool has_p_cores = false;
  std::vector<int> cpus;
  long min_khz = 0;
  long max_khz = 0;
  std::string why;
};



inline std::vector<int> gpu_parse_cpulist(const char* text) {
  std::vector<int> cpus;
  const char* p = text;
  while (p && *p) {
    while (*p == ' ' || *p == ',' || *p == '\t' || *p == '\n' || *p == '\r') ++p;
    if (!*p) break;
    char* end = nullptr;
    long a = strtol(p, &end, 10);
    if (end == p) break;
    p = end;
    long b = a;
    if (*p == '-') {
      b = strtol(p + 1, &end, 10);
      if (end == p + 1) break;
      p = end;
    }
    for (long c = a; c <= b; ++c) cpus.push_back(static_cast<int>(c));
  }
  return cpus;
}





inline std::vector<int> gpu_online(const std::vector<int>& cpuset,
                                   const std::vector<int>& online) {
  if (cpuset.empty()) return online;
  if (online.empty()) return cpuset;
  std::unordered_set<int> up(online.begin(), online.end());
  std::vector<int> both;
  for (int c : cpuset)
    if (up.count(c)) both.push_back(c);
  return both;
}




inline GpuPlan gpu_plan(const std::vector<GpuPolicy>& policies, const std::vector<int>& allowed) {
  GpuPlan plan;
  std::unordered_set<int> may_run(allowed.begin(), allowed.end());
  std::vector<GpuPolicy> live;
  for (const GpuPolicy& p : policies) {
    if (p.max_khz <= 0) continue;
    GpuPolicy q{p.max_khz, {}};
    for (int c : p.cpus)
      if (may_run.count(c)) q.cpus.push_back(c);
    if (q.cpus.empty()) continue;
    live.push_back(std::move(q));
  }
  char line[256];
  if (live.empty()) {


    snprintf(line, sizeof line, "none (%s)", policies.empty()
                 ? "no cpufreq policy to read: a virtual CPU, or a kernel without cpufreq"
                 : "no cluster of the policies may run in this process's cpuset");
    plan.why = line;
    return plan;
  }
  if (live.size() == 1) {
    snprintf(line, sizeof line, "none (one cluster that may run now: %zu CPUs at %ld kHz)",
             live[0].cpus.size(), live[0].max_khz);
    plan.why = line;
    return plan;
  }
  long min_khz = 0, max_khz = 0;
  size_t total = 0;
  for (const GpuPolicy& p : live) {
    if (!min_khz || p.max_khz < min_khz) min_khz = p.max_khz;
    if (p.max_khz > max_khz) max_khz = p.max_khz;
    total += p.cpus.size();
  }
  plan.min_khz = min_khz;
  plan.max_khz = max_khz;



  if (max_khz <= min_khz + min_khz / 10) {
    snprintf(line, sizeof line, "none (a symmetric CPU: %zu CPUs at %ld kHz)", total, min_khz);
    plan.why = line;
    return plan;
  }





  std::unordered_set<int> p_set;
  for (const GpuPolicy& p : live) {
    if (p.max_khz <= min_khz + min_khz / 20) continue;
    for (int c : p.cpus) p_set.insert(c);
  }




  if (p_set.size() < 4) {
    snprintf(line, sizeof line, "none (the P set is %zu of %zu CPUs: fewer than four)", p_set.size(),
             total);
    plan.why = line;
    return plan;
  }
  plan.cpus.assign(p_set.begin(), p_set.end());
  std::sort(plan.cpus.begin(), plan.cpus.end());
  plan.has_p_cores = true;
  snprintf(line, sizeof line, "the P set is %zu of the %zu CPUs that may run (%ld to %ld MHz)",
           plan.cpus.size(), total, min_khz / 1000, max_khz / 1000);
  plan.why = line;
  return plan;
}


class GpuPerf {
 public:

  struct Thread {
    int32_t tid = 0;
    std::string comm;
  };



  struct Seams {
    std::vector<GpuPolicy> (*policies)() = nullptr;
    std::vector<int> (*allowed)() = nullptr;
    std::vector<Thread> (*threads)() = nullptr;
    int (*set_nice)(int32_t tid, int nice_val) = nullptr;
    int (*set_cpus)(int32_t tid, const std::vector<int>& cpus) = nullptr;
    std::chrono::steady_clock::time_point (*now)() = nullptr;
  };


  explicit GpuPerf(void (*say)(const char* fmt, ...)) : say_(say) { defaults(); }

  GpuPerf(void (*say)(const char* fmt, ...), const Seams& seams) : say_(say), seams_(seams) {}


  void init() {
    std::lock_guard<std::mutex> hold(lock_);
    plan_locked();
  }


  bool has_p_cores() const { return plan_.has_p_cores; }
  const std::vector<int>& p_cpus() const { return plan_.cpus; }


  struct Refusal {
    bool refused = false;
    bool affinity = false;
    int error = 0;
  };




  bool boost_tid(int32_t tid, int nice_val, bool pin_p, Refusal* refused = nullptr) {
    Refusal r;
    if (seams_.set_nice(tid, nice_val) != 0) {
      r.refused = true;
      r.error = errno;
    }
    if (pin_p && plan_.has_p_cores && seams_.set_cpus(tid, plan_.cpus) != 0) {

      r.refused = true;
      r.affinity = true;
      r.error = errno;
    }
    if (refused) *refused = r;
    return !r.refused;
  }





  bool place_thread(int32_t tid, const char* comm) {
    std::lock_guard<std::mutex> hold(lock_);
    plan_locked();
    std::string name = comm ? comm : "";


    if (name.size() > 15) name.resize(15);
    return place_one_locked(Thread{tid, name});
  }



  void forget_thread(int32_t tid) {
    std::lock_guard<std::mutex> hold(lock_);
    boosted_.erase(tid);
  }




  void apply_placement() {
    std::lock_guard<std::mutex> hold(lock_);
    plan_locked();
    const auto now = seams_.now();
    if (!placed_at_.time_since_epoch().count() || now - placed_at_ >= std::chrono::milliseconds(500))
      placed_at_ = now;
    else
      return;
    std::unordered_set<int32_t> live;
    for (const Thread& t : seams_.threads()) {
      live.insert(t.tid);
      if (!is_frame_thread(t.comm)) continue;
      auto it = boosted_.find(t.tid);
      if (it != boosted_.end() && it->second == t.comm) continue;
      Refusal refused;
      if (boost_tid(t.tid, -8, true, &refused)) {
        boosted_[t.tid] = t.comm;
      } else if (refused.refused) {
        note_refusal(t.tid, t.comm, refused);
      }
    }
    for (auto it = boosted_.begin(); it != boosted_.end();)
      if (live.count(it->first)) ++it; else it = boosted_.erase(it);
  }





  bool place_thread(int32_t tid, const std::string& comm) {
    std::lock_guard<std::mutex> hold(lock_);
    plan_locked();
    auto it = boosted_.find(tid);
    if (it != boosted_.end() && it->second == comm) return true;
    Refusal refused;
    if (boost_tid(tid, -8, true, &refused)) {
      boosted_[tid] = comm;
      return true;
    }
    if (refused.refused) note_refusal(tid, comm, refused);
    return false;
  }



  static bool is_frame_thread(const std::string& comm) {
    const auto kind = FrameHint::classify_comm(comm.c_str());
    return kind == FrameHint::ThreadKind::kWindow || kind == FrameHint::ThreadKind::kFrame ||
           kind == FrameHint::ThreadKind::kVgpu || comm.compare(0, 11, "gpu-client-") == 0;
  }

  const GpuPlan& plan() const { return plan_; }

 private:



  bool place_one_locked(const Thread& t) {
    if (!is_frame_thread(t.comm)) return false;
    auto it = boosted_.find(t.tid);
    if (it != boosted_.end() && it->second == t.comm) return true;
    Refusal refused;
    if (boost_tid(t.tid, -8, true, &refused)) {
      boosted_[t.tid] = t.comm;
      return true;
    }
    if (refused.refused) note_refusal(t.tid, t.comm, refused);
    return false;
  }

  void note_refusal(int32_t tid, const std::string& comm, const Refusal& refused) {
    int& seen = refused.affinity ? affinity_refusals_ : nice_refusals_;
    if (seen >= 3) return;
    ++seen;
    say_("the CPU placement: %s for %s (%d) on tid %d was refused; the next scan tries it again",
         refused.affinity ? "the affinity" : "the render priority", comm.c_str(), refused.error,
         static_cast<int>(tid));
  }



  void plan_locked() {
    if (planned_) return;
    planned_ = true;
    plan_ = gpu_plan(seams_.policies(), seams_.allowed());
    if (!plan_.has_p_cores) {
      say_("the CPU placement: %s", plan_.why.c_str());
      return;
    }
    std::string cpus = format_cpus(plan_.cpus);
    say_("the CPU placement: %s; the frame threads get nice -8 on cpu %s", plan_.why.c_str(),
         cpus.c_str());
  }

  void defaults() {
    seams_.policies = &GpuPerf::sysfs_policies;
    seams_.allowed = &GpuPerf::self_allowed;
    seams_.threads = &GpuPerf::self_threads;
    seams_.set_nice = &GpuPerf::sys_set_nice;
    seams_.set_cpus = &GpuPerf::sys_set_cpus;
    seams_.now = &GpuPerf::steady_now;
  }


  static std::string format_cpus(const std::vector<int>& cpus) {
    std::string out;
    size_t i = 0;
    while (i < cpus.size()) {
      size_t j = i;
      while (j + 1 < cpus.size() && cpus[j + 1] == cpus[j] + 1) ++j;
      char part[32];
      if (i == j)
        snprintf(part, sizeof part, "%d", cpus[i]);
      else
        snprintf(part, sizeof part, "%d-%d", cpus[i], cpus[j]);
      if (!out.empty()) out += ",";
      out += part;
      i = j + 1;
    }
    return out;
  }


  static long read_number(const char* path) {
    FILE* f = fopen(path, "r");
    if (!f) return 0;
    long v = 0;
    if (fscanf(f, "%ld", &v) != 1) v = 0;
    fclose(f);
    return v;
  }

  static std::string read_text(const char* path) {
    std::string text;
    FILE* f = fopen(path, "r");
    if (!f) return text;
    char buf[256];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = '\0';
    text = buf;
    return text;
  }


  static std::vector<GpuPolicy> sysfs_policies() {
    std::vector<GpuPolicy> policies;
    DIR* d = opendir("/sys/devices/system/cpu/cpufreq");
    if (!d) return policies;
    while (dirent* e = readdir(d)) {
      if (strncmp(e->d_name, "policy", 6) != 0) continue;
      char path[256];
      snprintf(path, sizeof path, "/sys/devices/system/cpu/cpufreq/%.32s/cpuinfo_max_freq",
               e->d_name);
      long khz = read_number(path);
      if (khz <= 0) continue;
      snprintf(path, sizeof path, "/sys/devices/system/cpu/cpufreq/%.32s/related_cpus", e->d_name);
      std::string cpus = read_text(path);
      if (cpus.empty()) continue;
      GpuPolicy p;
      p.max_khz = khz;
      p.cpus = gpu_parse_cpulist(cpus.c_str());
      if (p.cpus.empty()) continue;
      policies.push_back(std::move(p));
    }
    closedir(d);
    return policies;
  }




  static std::vector<int> self_allowed() {
    std::vector<int> cpus;
    FILE* f = fopen("/proc/self/status", "r");
    if (f) {
      char line[512];
      while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "Cpus_allowed_list:", 18) != 0) continue;
        cpus = gpu_parse_cpulist(line + 18);
        break;
      }
      fclose(f);
    }
    std::string text = read_text("/sys/devices/system/cpu/online");
    return gpu_online(cpus, gpu_parse_cpulist(text.c_str()));
  }


  static std::vector<Thread> self_threads() {
    std::vector<Thread> threads;
    DIR* d = opendir("/proc/self/task");
    if (!d) return threads;
    while (dirent* e = readdir(d)) {
      if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
      char path[96];
      snprintf(path, sizeof path, "/proc/self/task/%.12s/comm", e->d_name);
      std::string comm = read_text(path);
      while (!comm.empty() && (comm.back() == '\n' || comm.back() == '\r')) comm.pop_back();
      Thread t;
      t.tid = static_cast<int32_t>(atoi(e->d_name));
      t.comm = comm;
      threads.push_back(std::move(t));
    }
    closedir(d);
    return threads;
  }

  static int sys_set_nice(int32_t tid, int nice_val) {
    return setpriority(PRIO_PROCESS, static_cast<id_t>(tid), nice_val);
  }

  static int sys_set_cpus(int32_t tid, const std::vector<int>& cpus) {
    cpu_set_t mask;
    CPU_ZERO(&mask);
    for (int c : cpus) {
      if (c < 0 || c >= CPU_SETSIZE) continue;
      CPU_SET(c, &mask);
    }
    if (CPU_COUNT(&mask) == 0) {
      errno = EINVAL;
      return -1;
    }
    return sched_setaffinity(tid, sizeof mask, &mask);
  }

  static std::chrono::steady_clock::time_point steady_now() { return std::chrono::steady_clock::now(); }

  void (*say_)(const char* fmt, ...) = nullptr;
  Seams seams_{};
  std::mutex lock_;
  GpuPlan plan_{};
  bool planned_ = false;
  int nice_refusals_ = 0;
  int affinity_refusals_ = 0;


  std::unordered_map<int32_t, std::string> boosted_;
  std::chrono::steady_clock::time_point placed_at_{};
};
