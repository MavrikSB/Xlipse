// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <dirent.h>
#include <sched.h>
#include <sys/resource.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

#include "lock.h"

namespace idroid::cpu_topo {

struct Info {
  int total = 1;
  int p_cpus = 1;
  int e_cpus = 0;
  bool heterogeneous = false;
  bool can_restore_nice = false;
  int min_nice = 0;
  cpu_set_t all_mask;
  cpu_set_t p_mask;
  cpu_set_t e_mask;
};

struct ThreadSched {
  int tid = 0;
  cpu_set_t base{};
  int base_nice = 0;
  int8_t req_tier = 1;
};

inline Info g_info;
inline bool g_initialized = false;
inline std::atomic<bool> g_proc_bg{false};
inline Lock g_sched_lock;
inline int g_sched_pid = 0;
constexpr int kMaxTrackedThreads = 1024;
inline ThreadSched g_threads[kMaxTrackedThreads];
inline int g_nthreads = 0;
inline cpu_set_t g_proc_base_mask;
inline bool g_proc_base_set = false;
inline thread_local int8_t t_applied_tier = -128;

inline void parse_cpu_list(const char* s, cpu_set_t* out, int* count) {
  const char* p = s;
  while (*p) {
    while (*p == ' ' || *p == '\t' || *p == ',' || *p == '\n' || *p == '\r') ++p;
    if (!*p) break;
    char* end = nullptr;
    long a = strtol(p, &end, 10);
    if (end == p) break;
    p = end;
    long b = a;
    if (*p == '-') {
      b = strtol(p + 1, &end, 10);
      if (end > p + 1) p = end;
    }
    for (long c = a; c <= b && c >= 0 && c < CPU_SETSIZE; ++c) {
      if (!CPU_ISSET(static_cast<int>(c), out)) {
        CPU_SET(static_cast<int>(c), out);
        ++(*count);
      }
    }
  }
}

inline bool capacity_fallback(int ncpu) {
  long caps[CPU_SETSIZE];
  long lo = 0, hi = 0;
  for (int i = 0; i < ncpu; ++i) {
    char path[128];
    snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpu_capacity", i);
    FILE* f = fopen(path, "r");
    if (!f) return false;
    long v = 0;
    const bool ok = fscanf(f, "%ld", &v) == 1;
    fclose(f);
    if (!ok || v <= 0) return false;
    caps[i] = v;
    if (lo == 0 || v < lo) lo = v;
    if (v > hi) hi = v;
  }
  if (hi <= lo + lo / 10) return false;
  CPU_ZERO(&g_info.e_mask);
  CPU_ZERO(&g_info.p_mask);
  for (int i = 0; i < ncpu; ++i) {
    if (caps[i] <= lo + lo / 20)
      CPU_SET(i, &g_info.e_mask);
    else
      CPU_SET(i, &g_info.p_mask);
  }
  const int pc = CPU_COUNT(&g_info.p_mask), ec = CPU_COUNT(&g_info.e_mask);
  if (pc <= 0 || ec <= 0) {
    CPU_ZERO(&g_info.p_mask);
    CPU_ZERO(&g_info.e_mask);
    return false;
  }
  g_info.p_cpus = pc;
  g_info.e_cpus = ec;
  g_info.heterogeneous = true;
  return true;
}

inline void init() {
  if (g_initialized) return;
  g_initialized = true;

  int ncpu = static_cast<int>(sysconf(_SC_NPROCESSORS_CONF));
  if (ncpu < 1) ncpu = 1;
  if (ncpu > CPU_SETSIZE) ncpu = CPU_SETSIZE;

  g_info.total = ncpu;
  g_info.p_cpus = ncpu;
  g_info.e_cpus = 0;
  g_info.heterogeneous = false;
  g_info.can_restore_nice = false;
  g_info.min_nice = 0;
  struct rlimit rl {};
  if (getrlimit(RLIMIT_NICE, &rl) == 0 && rl.rlim_cur >= 20) {
    g_info.can_restore_nice = true;
    int m = 20 - static_cast<int>(rl.rlim_cur > 40 ? 40 : rl.rlim_cur);
    g_info.min_nice = m < -8 ? -8 : m;
  }
  CPU_ZERO(&g_info.all_mask);
  CPU_ZERO(&g_info.p_mask);
  CPU_ZERO(&g_info.e_mask);
  for (int i = 0; i < ncpu; ++i) CPU_SET(i, &g_info.all_mask);
  if (sched_getaffinity(0, sizeof g_proc_base_mask, &g_proc_base_mask) == 0 &&
      CPU_COUNT(&g_proc_base_mask) > 0) {
    g_proc_base_set = true;
  } else {
    g_proc_base_mask = g_info.all_mask;
    g_proc_base_set = true;
  }

  struct Policy {
    long max_khz;
    cpu_set_t mask;
    int count;
  };
  Policy policies[16]{};
  int npol = 0;
  long min_khz = 0, max_khz = 0;

  DIR* dir = opendir("/sys/devices/system/cpu/cpufreq");
  if (!dir) {
    capacity_fallback(ncpu);
    return;
  }
  while (dirent* e = readdir(dir)) {
    if (strncmp(e->d_name, "policy", 6) != 0 || npol >= 16) continue;
    char path[256], buf[256];
    snprintf(path, sizeof path, "/sys/devices/system/cpu/cpufreq/%s/cpuinfo_max_freq", e->d_name);
    FILE* f = fopen(path, "r");
    if (!f) continue;
    long khz = 0;
    if (fscanf(f, "%ld", &khz) != 1) khz = 0;
    fclose(f);
    if (khz <= 0) continue;

    snprintf(path, sizeof path, "/sys/devices/system/cpu/cpufreq/%s/related_cpus", e->d_name);
    f = fopen(path, "r");
    if (!f) continue;
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = '\0';

    Policy& pol = policies[npol];
    pol.max_khz = khz;
    CPU_ZERO(&pol.mask);
    pol.count = 0;
    parse_cpu_list(buf, &pol.mask, &pol.count);
    if (pol.count <= 0) continue;
    if (min_khz == 0 || khz < min_khz) min_khz = khz;
    if (khz > max_khz) max_khz = khz;
    ++npol;
  }
  closedir(dir);

  if (npol < 2 || max_khz <= min_khz + min_khz / 10) {
    capacity_fallback(ncpu);
    return;
  }

  cpu_set_t seen;
  CPU_ZERO(&seen);
  bool overlap = false;
  for (int i = 0; i < npol; ++i) {
    bool is_e = (policies[i].max_khz <= min_khz + min_khz / 20);
    for (int c = 0; c < ncpu; ++c) {
      if (!CPU_ISSET(c, &policies[i].mask)) continue;
      if (CPU_ISSET(c, &seen)) overlap = true;
      CPU_SET(c, &seen);
      if (is_e)
        CPU_SET(c, &g_info.e_mask);
      else
        CPU_SET(c, &g_info.p_mask);
    }
  }
  const int pc = CPU_COUNT(&g_info.p_mask), ec = CPU_COUNT(&g_info.e_mask);
  if (!overlap && pc > 0 && ec > 0 && pc + ec == ncpu) {
    g_info.p_cpus = pc;
    g_info.e_cpus = ec;
    g_info.heterogeneous = true;
  } else {
    CPU_ZERO(&g_info.p_mask);
    CPU_ZERO(&g_info.e_mask);
    capacity_fallback(ncpu);
  }
}

inline const Info& info() {
  if (!g_initialized) init();
  return g_info;
}

inline uint8_t cluster_count(const Info& t) { return t.heterogeneous ? 2 : 1; }

inline void fill_cpu_to_cluster(const Info& t, uint8_t* table, size_t len) {
  if (!table || len == 0) return;
  memset(table, 0, len);
  if (!t.heterogeneous) return;
  const size_t total = t.total > 0 ? static_cast<size_t>(t.total) : 0;
  const size_t limit = total < len ? total : len;
  for (size_t c = 0; c < limit && c < static_cast<size_t>(CPU_SETSIZE); ++c) {
    table[c] = CPU_ISSET(static_cast<int>(c), &t.p_mask) ? 1 : 0;
  }
}

inline int8_t tier_for_qos(uint32_t qos) {
  if (qos >= 6) return 3;
  if (qos == 5) return 2;
  if (qos == 4) return 1;
  if (qos == 3) return 0;
  return -1;
}

inline int nice_for_tier(int8_t tier) {
  switch (tier) {
    case 3: return -8;
    case 2: return -4;
    case 1: return 0;
    case 0: return 6;
    default: return 15;
  }
}

inline void sched_check_fork_locked() {
  int pid = getpid();
  if (g_sched_pid != pid) {
    g_sched_pid = pid;
    g_nthreads = 0;
  }
}

inline int current_nice_of(int tid) {
  errno = 0;
  int nv = getpriority(PRIO_PROCESS, static_cast<id_t>(tid));
  return errno == 0 ? nv : 0;
}

inline ThreadSched* find_or_add_locked(int tid, const cpu_set_t* explicit_base = nullptr,
                                       const int* explicit_nice = nullptr) {
  sched_check_fork_locked();
  for (int i = 0; i < g_nthreads; ++i)
    if (g_threads[i].tid == tid) return &g_threads[i];
  cpu_set_t base{};
  if (explicit_base) {
    base = *explicit_base;
  } else if (sched_getaffinity(tid, sizeof base, &base) != 0) {
    return nullptr;
  }
  const int bnice = explicit_nice ? *explicit_nice : current_nice_of(tid);
  if (g_nthreads < kMaxTrackedThreads) {
    ThreadSched& s = g_threads[g_nthreads++];
    s.tid = tid;
    s.base = base;
    s.base_nice = bnice;
    s.req_tier = 1;
    return &s;
  }
  char path[64];
  for (int i = 0; i < g_nthreads; ++i) {
    snprintf(path, sizeof path, "/proc/self/task/%d", g_threads[i].tid);
    if (access(path, F_OK) != 0) {
      g_threads[i].tid = tid;
      g_threads[i].base = base;
      g_threads[i].base_nice = bnice;
      g_threads[i].req_tier = 1;
      return &g_threads[i];
    }
  }
  return nullptr;
}

inline bool capture_baseline(cpu_set_t* out, int* out_nice = nullptr) {
  const Info& t = info();
  if (!t.heterogeneous) return false;
  Hold h(g_sched_lock);
  const int tid = static_cast<int>(gettid());
  sched_check_fork_locked();
  for (int i = 0; i < g_nthreads; ++i) {
    if (g_threads[i].tid == tid) {
      *out = g_threads[i].base;
      if (out_nice) *out_nice = g_threads[i].base_nice;
      return true;
    }
  }
  const cpu_set_t base = g_proc_base_set ? g_proc_base_mask : g_info.all_mask;
  ThreadSched* s = find_or_add_locked(tid, &base);
  if (!s) return false;
  *out = s->base;
  if (out_nice) *out_nice = s->base_nice;
  return true;
}

inline void set_thread_baseline(const cpu_set_t& base, int base_nice = 0) {
  const Info& t = info();
  if (!t.heterogeneous) return;
  Hold h(g_sched_lock);
  int tid = static_cast<int>(gettid());
  ThreadSched* s = find_or_add_locked(tid, &base, &base_nice);
  if (s) {
    s->base = base;
    s->base_nice = base_nice;
  }
}

inline bool apply_effective_to(int tid, int8_t eff_tier, const cpu_set_t& base, int base_nice = 0) {
  const Info& t = info();
  if (t.can_restore_nice) {
    int nv = eff_tier == 1 ? base_nice : nice_for_tier(eff_tier);
    if (nv < t.min_nice) nv = t.min_nice;
    setpriority(PRIO_PROCESS, static_cast<id_t>(tid), nv);
  }
  const cpu_set_t* want = &t.all_mask;
  if (eff_tier <= -1 && t.e_cpus >= 2)
    want = &t.e_mask;
  else if (eff_tier >= 3 && t.p_cpus >= 4)
    want = &t.p_mask;
  cpu_set_t eff;
  CPU_AND(&eff, want, &base);
  if (CPU_COUNT(&eff) == 0) eff = base;
  return sched_setaffinity(tid, sizeof eff, &eff) == 0;
}

inline bool apply_tier(int8_t tier) {
  const Info& t = info();
  if (!t.heterogeneous) return true;
  const int tid = static_cast<int>(gettid());
  cpu_set_t base{};
  int base_nice = 0;
  bool ok = false;
  {
    Hold h(g_sched_lock);
    if (ThreadSched* s = find_or_add_locked(tid)) {
      s->req_tier = tier;
      base = s->base;
      base_nice = s->base_nice;
      ok = true;
    }
  }
  if (!ok) return false;
  const int8_t eff_tier = g_proc_bg.load(std::memory_order_relaxed) ? -1 : tier;
  return apply_effective_to(tid, eff_tier, base, base_nice);
}

inline void reset_after_fork(const cpu_set_t* parent_base, int parent_nice = 0) {
  t_applied_tier = -128;
  new (&g_sched_lock) Lock();
  g_sched_pid = getpid();
  g_nthreads = 0;
  g_proc_bg.store(false, std::memory_order_relaxed);
  if (!info().heterogeneous || !parent_base) return;
  const int tid = static_cast<int>(gettid());
  ThreadSched& s = g_threads[g_nthreads++];
  s.tid = tid;
  s.base = *parent_base;
  s.base_nice = parent_nice;
  s.req_tier = 1;
  apply_effective_to(tid, 1, *parent_base, parent_nice);
}

inline void set_process_background(bool bg) {
  {
    Hold h(g_sched_lock);
    sched_check_fork_locked();
    g_proc_bg.store(bg, std::memory_order_relaxed);
  }
  const Info& t = info();
  if (!t.heterogeneous) return;
  DIR* d = opendir("/proc/self/task");
  if (!d) {
    const int tid = static_cast<int>(gettid());
    cpu_set_t base{};
    int base_nice = 0;
    int8_t req = 1;
    {
      Hold h(g_sched_lock);
      if (ThreadSched* s = find_or_add_locked(tid)) {
        base = s->base;
        base_nice = s->base_nice;
        req = s->req_tier;
      } else {
        return;
      }
    }
    apply_effective_to(tid, bg ? -1 : req, base, base_nice);
    return;
  }
  while (dirent* e = readdir(d)) {
    if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
    int tid = static_cast<int>(strtol(e->d_name, nullptr, 10));
    cpu_set_t base{};
    int base_nice = 0;
    int8_t req = 1;
    bool ok = false;
    {
      Hold h(g_sched_lock);
      if (ThreadSched* s = find_or_add_locked(tid)) {
        base = s->base;
        base_nice = s->base_nice;
        req = s->req_tier;
        ok = true;
      }
    }
    if (ok) apply_effective_to(tid, bg ? -1 : req, base, base_nice);
  }
  closedir(d);
}

inline void apply_qos(uint32_t qos, int8_t* last_tier = nullptr) {
  const int8_t req_tier = tier_for_qos(qos);
  const int8_t eff_tier = g_proc_bg.load(std::memory_order_relaxed) ? -1 : req_tier;
  if (last_tier) {
    if (*last_tier == eff_tier) {
      if (info().heterogeneous && g_proc_bg.load(std::memory_order_relaxed)) {
        Hold h(g_sched_lock);
        if (ThreadSched* s = find_or_add_locked(static_cast<int>(gettid()))) s->req_tier = req_tier;
      }
      return;
    }
  }
  if (apply_tier(req_tier) && last_tier) *last_tier = eff_tier;
}

inline void apply_qos_cached(uint32_t qos) { apply_qos(qos, &t_applied_tier); }

inline void forget_applied_tier() { t_applied_tier = -128; }

inline uint32_t qos_from_pthread_priority(uint64_t pp) {
  uint32_t bits = static_cast<uint32_t>((pp >> 8) & 0x3fff);
  return bits ? static_cast<uint32_t>(__builtin_ctz(bits)) + 1 : 0;
}

inline int8_t tier_for_create_flags(uint32_t flags) {
  if (!(flags & 0x08000000u)) return 1;
  return tier_for_qos(qos_from_pthread_priority(flags & 0x00ffffffu));
}

inline int qos_max_parallelism(const Info& t, uint64_t qos, uint64_t flags) {
  constexpr uint64_t kCountLogical = 0x1;
  constexpr uint64_t kRealtime = 0x2;
  constexpr uint64_t kClusterShared = 0x4;
  if (flags & ~(kCountLogical | kRealtime | kClusterShared)) return -1;
  if (flags & kClusterShared) return -2;
  if (flags & kRealtime) {
    if (qos != 0) return -1;
    return t.heterogeneous ? t.p_cpus : t.total;
  }
  if (qos < 1 || qos > 6) return -1;
  if (t.heterogeneous && qos <= 2) return t.e_cpus;
  return t.total;
}

inline uint64_t cpu_register(const Info& t, uint32_t cpu) {
  uint8_t cluster[256];
  fill_cpu_to_cluster(t, cluster, sizeof cluster);
  return cpu | (cpu < sizeof cluster ? static_cast<uint64_t>(cluster[cpu]) << 12 : 0);
}

inline uint32_t thread_cpu(const Info& t, uint32_t n) {
  if (t.total < 1) return 0;
  if (!t.heterogeneous) return n % static_cast<uint32_t>(t.total);
  const bool on_p = n % 2 == 0;
  uint32_t nth = n / 2 % static_cast<uint32_t>(on_p ? t.p_cpus : t.e_cpus);
  for (int c = 0; c < t.total; ++c) {
    if (CPU_ISSET(c, on_p ? &t.p_mask : &t.e_mask) && nth-- == 0) return static_cast<uint32_t>(c);
  }
  return 0;
}

}
