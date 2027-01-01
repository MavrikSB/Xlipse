// SPDX-License-Identifier: GPL-3.0-or-later

#include "mig.h"

#include "statusmem.h"

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/sysinfo.h>
#include <sys/uio.h>
#include <unistd.h>
#include <time.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <vector>

#include "identity.h"
#include "log.h"
#include "maps_reader.h"
#include "path.h"
#include "vm.h"
#include "threads.h"
#include "ipc.h"
#include "kcdata.h"
#include "proc.h"
#include "memobj.h"
#include "iokit.h"
#include "isa_compat.h"
#include "signals.h"
#include "trap.h"
#include "gen/mig_names.inc"

namespace idroid { extern char g_exe_path[1024]; }

namespace idroid::mig {
namespace {

constexpr int32_t KERN_SUCCESS = 0;
constexpr int32_t KERN_INVALID_ARGUMENT = 4;
constexpr int32_t KERN_FAILURE = 5;
constexpr int32_t KERN_NOT_SUPPORTED = 46;
constexpr int32_t MIG_BAD_ID = -303;

constexpr uint32_t MACH_MSGH_BITS_COMPLEX = 0x80000000u;
constexpr uint32_t MACH_MSG_TYPE_MOVE_SEND = 17;
constexpr uint32_t MACH_MSG_TYPE_MOVE_SEND_ONCE = 18;
constexpr uint32_t MACH_MSG_TYPE_COPY_SEND = 19;
constexpr uint32_t MACH_MSG_PORT_DESCRIPTOR = 0;

const char* routine_name(uint32_t id) {
  for (const auto& m : gen::kMigNames)
    if (m.id == id) return m.name;
  return "?";
}

template <typename T>
T arg(const Request& rq, uint32_t off) {
  T v{};
  if (off <= rq.data_size && rq.data_size - off >= sizeof v) memcpy(&v, rq.data + off, sizeof v);
  return v;
}

class Reply {
 public:
  Reply(const Request& rq, uint8_t* out, uint32_t cap) : rq_(rq), out_(out), cap_(cap) {}

  MethodReply method_buffer() const {
    constexpr uint32_t prefix = 24 + 8 + 4;
    if (cap_ < prefix) return {};
    return {out_ + prefix, cap_ - prefix};
  }

  uint32_t simple(int32_t ret, const void* data = nullptr, uint32_t len = 0) {
    begin_simple(ret);
    if (len) put(data, len);
    return finish();
  }

  uint32_t ool_ports(const uint32_t* names, uint32_t count, uint32_t disposition, const void* data,
                     uint32_t len) {
    header(true);
    uint32_t one = 1;
    put(&one, 4);
    uint64_t addr = reinterpret_cast<uint64_t>(names);
    uint8_t d[16] = {};
    memcpy(d, &addr, 8);
    d[8] = 0;
    d[9] = 1;
    d[10] = static_cast<uint8_t>(disposition);
    d[11] = 2;
    memcpy(d + 12, &count, 4);
    put(d, 16);
    put_ndr();
    if (len) put(data, len);
    return finish();
  }

  uint32_t spec(const ReplySpec& sp) {
    bool complex = sp.ret == 0 && (!sp.ports.empty() || sp.has_ool);
    if (!complex && sp.ret == 0 && sp.method.written) {
      begin_simple(sp.ret);
      size_ += sp.method.written;
      return finish();
    }
    if (!complex) return simple(sp.ret, sp.payload.data(), static_cast<uint32_t>(sp.payload.size()));
    header(true);
    uint32_t count = static_cast<uint32_t>(sp.ports.size()) + (sp.has_ool ? 1 : 0);
    put(&count, 4);
    for (uint32_t name : sp.ports) {
      uint32_t pad1 = 0, bits = (sp.port_disposition << 16);
      put(&name, 4);
      put(&pad1, 4);
      put(&bits, 4);
    }
    if (sp.has_ool) {
      uint64_t addr = reinterpret_cast<uint64_t>(sp.ool);
      uint8_t d[16] = {};
      memcpy(d, &addr, 8);
      d[9] = 0;
      d[11] = 1;
      memcpy(d + 12, &sp.ool_len, 4);
      put(d, 16);
    }
    if (!sp.payload.empty()) {
      put_ndr();
      put(sp.payload.data(), static_cast<uint32_t>(sp.payload.size()));
    }
    return finish();
  }

  uint32_t ports(const uint32_t* names, const uint32_t* dispositions, uint32_t n,
                 const void* data = nullptr, uint32_t len = 0) {
    header(true);
    put(&n, 4);
    for (uint32_t i = 0; i < n; ++i) {
      uint32_t name = names[i], pad1 = 0;
      uint32_t bits = (dispositions[i] << 16) | (MACH_MSG_PORT_DESCRIPTOR << 24);
      put(&name, 4);
      put(&pad1, 4);
      put(&bits, 4);
    }
    if (len) {
      put_ndr();
      put(data, len);
    }
    return finish();
  }

 private:
  void begin_simple(int32_t ret) {
    header(false);
    put_ndr();
    put(&ret, 4);
  }
  void header(bool complex) {
    size_ = 24;
    complex_ = complex;
  }
  void put(const void* p, uint32_t n) {
    if (size_ + n <= cap_) memcpy(out_ + size_, p, n);
    size_ += n;
  }
  void put_ndr() {
    static const uint8_t kNdr[8] = {0, 0, 0, 0, 1, 0, 0, 0};
    put(kNdr, 8);
  }
  uint32_t finish() {
    uint32_t bits = (MACH_MSG_TYPE_MOVE_SEND_ONCE << 8) | (complex_ ? MACH_MSGH_BITS_COMPLEX : 0);
    uint32_t h[6] = {bits, size_, 0, rq_.local, 0, rq_.id + 100};
    if (cap_ >= 24) memcpy(out_, h, 24);
    uint32_t trailer[2] = {0, 8};
    if (size_ + 8 <= cap_) memcpy(out_ + size_, trailer, 8);
    return size_;
  }
  const Request& rq_;
  uint8_t* out_;
  uint32_t cap_;
  uint32_t size_ = 0;
  bool complex_ = false;
};

int ncpu() {
  static const int cached = [] {
    long n = sysconf(_SC_NPROCESSORS_CONF);
    return n > 0 ? static_cast<int>(n) : 1;
  }();
  return cached;
}

struct CpuIdleTrack {
  bool init = false;
  bool was_offline = false;
  uint64_t prev_elapsed = 0;
  uint64_t prev_raw_idle = 0;
  uint64_t prev_raw_usage = 0;
  uint64_t virtual_idle = 0;
  uint64_t excess_idle = 0;
  uint64_t credited_busy = 0;
  uint64_t acc_busy = 0;
  uint64_t acc_idle = 0;
};
std::mutex g_cpuidle_mu;
std::vector<CpuIdleTrack> g_cpuidle_track;

void processor_load(uint32_t* ticks, int count) {
  if (FILE* stat = fopen("/proc/stat", "re")) {
    char line[512];
    while (fgets(line, sizeof line, stat)) {
      int cpu;
      unsigned long long user, nice, system, idle, wait, irq, soft;
      if (sscanf(line, "cpu%d %llu %llu %llu %llu %llu %llu %llu", &cpu, &user, &nice,
                 &system, &idle, &wait, &irq, &soft) != 8 || cpu < 0 || cpu >= count) continue;
      auto* row = ticks + cpu * 4;
      row[0] = user;
      row[1] = system + irq + soft;
      row[2] = idle + wait;
      row[3] = nice;
    }
    fclose(stat);
    return;
  }
  auto read_u64 = [](const char* path, uint64_t* out) -> bool {
    int fd = ::open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    char buf[64] = {};
    ssize_t n = ::read(fd, buf, sizeof(buf) - 1);
    ::close(fd);
    if (n <= 0) return false;
    unsigned long long v = 0;
    if (sscanf(buf, "%llu", &v) != 1) return false;
    *out = static_cast<uint64_t>(v);
    return true;
  };
  auto read_cpuidle = [&](int cpu, uint64_t* idle_out, uint64_t* usage_out) -> bool {
    uint64_t idle = 0, usage = 0;
    int state = 0;
    for (;; ++state) {
      char path[128];
      snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpuidle/state%d/time", cpu, state);
      uint64_t us = 0;
      if (!read_u64(path, &us)) break;
      idle += us;
      snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpuidle/state%d/usage", cpu, state);
      uint64_t cnt = 0;
      if (read_u64(path, &cnt)) usage += cnt;
    }
    *idle_out = idle;
    *usage_out = usage;
    return state > 0;
  };
  auto cpu_is_offline = [&](int cpu) -> bool {
    char path[96];
    snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/online", cpu);
    uint64_t online = 1;
    return read_u64(path, &online) && online == 0;
  };
  auto cpu_at_min_freq = [&](int cpu) -> bool {
    char path[128];
    uint64_t cur = 0, min_f = 0, max_f = 0;
    snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq", cpu);
    if (!read_u64(path, &cur)) return false;
    snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_min_freq", cpu);
    if (!read_u64(path, &min_f)) return false;
    snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", cpu);
    if (!read_u64(path, &max_f) || max_f <= min_f) return false;
    return cur <= min_f + (max_f - min_f) / 10;
  };
  auto nudge_cpu = [](int cpu, int total_cpus) -> bool {
    if (cpu < 0 || total_cpus <= 0) return false;
    int set_cpus = std::max(total_cpus, cpu + 1);
    size_t sz = CPU_ALLOC_SIZE(set_cpus);
    cpu_set_t* orig = CPU_ALLOC(set_cpus);
    cpu_set_t* one = CPU_ALLOC(set_cpus);
    if (!orig || !one) {
      if (orig) CPU_FREE(orig);
      if (one) CPU_FREE(one);
      return false;
    }
    bool nudged = false;
    CPU_ZERO_S(sz, orig);
    if (sched_getaffinity(0, sz, orig) == 0 && CPU_ISSET_S(cpu, sz, orig)) {
      CPU_ZERO_S(sz, one);
      CPU_SET_S(cpu, sz, one);
      if (sched_setaffinity(0, sz, one) == 0) {
        sched_yield();
        sched_setaffinity(0, sz, orig);
        nudged = true;
      }
    }
    CPU_FREE(orig);
    CPU_FREE(one);
    return nudged;
  };

  std::lock_guard<std::mutex> lk(g_cpuidle_mu);
  timespec ts{};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  uint64_t elapsed =
      static_cast<uint64_t>(ts.tv_sec) * 1000000ull + static_cast<uint64_t>(ts.tv_nsec) / 1000;

  if (static_cast<int>(g_cpuidle_track.size()) != count) {
    g_cpuidle_track.assign(static_cast<size_t>(count), CpuIdleTrack{});
  }
  auto apply_confirmed_idle = [](CpuIdleTrack& tr, uint64_t dt, uint64_t d_raw) -> uint64_t {
    uint64_t avail_idle = tr.excess_idle + d_raw;
    if (avail_idle >= tr.virtual_idle) {
      avail_idle -= tr.virtual_idle;
      tr.virtual_idle = 0;
    } else {
      tr.virtual_idle -= avail_idle;
      avail_idle = 0;
    }
    if (avail_idle > dt) {
      tr.excess_idle = std::min<uint64_t>({avail_idle - dt, tr.credited_busy, 10'000'000ull});
      tr.credited_busy -= tr.excess_idle;
      return dt;
    }
    tr.excess_idle = 0;
    return avail_idle;
  };
  for (int cpu = 0; cpu < count; ++cpu) {
    auto& tr = g_cpuidle_track[static_cast<size_t>(cpu)];
    if (cpu_is_offline(cpu)) {
      if (!tr.init) {
        tr.init = true;
        tr.was_offline = true;
        tr.prev_elapsed = elapsed;
        tr.acc_busy = 0;
        tr.acc_idle = elapsed;
      } else {
        uint64_t dt = elapsed >= tr.prev_elapsed ? (elapsed - tr.prev_elapsed) : 0;
        tr.acc_idle += dt;
        tr.was_offline = true;
        tr.prev_elapsed = elapsed;
      }
      ticks[cpu * 4] = static_cast<uint32_t>(tr.acc_busy / 10000);
      ticks[cpu * 4 + 2] = static_cast<uint32_t>(tr.acc_idle / 10000);
      continue;
    }
    uint64_t raw_idle = 0, raw_usage = 0;
    if (!read_cpuidle(cpu, &raw_idle, &raw_usage)) {
      if (tr.init) {
        ticks[cpu * 4] = static_cast<uint32_t>(tr.acc_busy / 10000);
        ticks[cpu * 4 + 2] = static_cast<uint32_t>(tr.acc_idle / 10000);
      }
      continue;
    }
    if (!tr.init) {
      tr.init = true;
      tr.was_offline = false;
      tr.prev_elapsed = elapsed;
      tr.prev_raw_idle = raw_idle;
      tr.prev_raw_usage = raw_usage;
      tr.virtual_idle = 0;
      tr.excess_idle = 0;
      tr.credited_busy = 0;
      tr.acc_busy = elapsed > raw_idle ? (elapsed - raw_idle) : 0;
      tr.acc_idle = raw_idle;
    } else if (tr.was_offline) {
      uint64_t dt = elapsed >= tr.prev_elapsed ? (elapsed - tr.prev_elapsed) : 0;
      tr.acc_idle += dt;
      tr.was_offline = false;
      tr.prev_elapsed = elapsed;
      tr.prev_raw_idle = raw_idle;
      tr.prev_raw_usage = raw_usage;
      tr.virtual_idle = 0;
      tr.excess_idle = 0;
      tr.credited_busy = 0;
    } else {
      uint64_t dt = elapsed >= tr.prev_elapsed ? (elapsed - tr.prev_elapsed) : 0;
      uint64_t net_idle = 0;
      if (dt > 0) {
        if (raw_idle == tr.prev_raw_idle && raw_usage == tr.prev_raw_usage) {
          if (cpu_at_min_freq(cpu)) {
            net_idle = dt;
            if (tr.excess_idle >= dt) {
              tr.excess_idle -= dt;
            } else {
              tr.virtual_idle += (dt - tr.excess_idle);
              tr.excess_idle = 0;
            }
          } else {
            if (nudge_cpu(cpu, count)) {
              read_cpuidle(cpu, &raw_idle, &raw_usage);
            }
            uint64_t d_raw = raw_idle >= tr.prev_raw_idle ? (raw_idle - tr.prev_raw_idle) : 0;
            net_idle = apply_confirmed_idle(tr, dt, d_raw);
          }
        } else {
          uint64_t d_raw = raw_idle >= tr.prev_raw_idle ? (raw_idle - tr.prev_raw_idle) : 0;
          net_idle = apply_confirmed_idle(tr, dt, d_raw);
        }
        tr.acc_idle += net_idle;
        tr.acc_busy += (dt - net_idle);
        tr.credited_busy += (dt - net_idle);
      }
      tr.prev_elapsed = elapsed;
      tr.prev_raw_idle = raw_idle;
      tr.prev_raw_usage = raw_usage;
    }
    ticks[cpu * 4] = static_cast<uint32_t>(tr.acc_busy / 10000);
    ticks[cpu * 4 + 2] = static_cast<uint32_t>(tr.acc_idle / 10000);
  }
}
uint64_t memsize() {
  static const uint64_t cached = [] {
    struct sysinfo si{};
    sysinfo(&si);
    return static_cast<uint64_t>(si.totalram) * si.mem_unit;
  }();
  return cached;
}

uint64_t host_page_size() {
  static const uint64_t cached = [] {
    long p = sysconf(_SC_PAGESIZE);
    return p > 0 ? static_cast<uint64_t>(p) : 4096ull;
  }();
  return cached;
}

std::atomic<pid_t> s_cached_pid{0};
std::atomic<uint64_t> s_last_ms{0};
std::atomic<uint64_t> s_rss{0};
std::atomic<uint64_t> s_rss_peak{0};
std::atomic<uint64_t> s_anon{0};
std::atomic<uint64_t> s_file{0};
std::atomic<uint64_t> s_swap{0};
std::atomic<unsigned> s_split{0};
std::atomic_flag s_cache_lock;

void reset_task_mem_cache() {
  s_cache_lock.clear(std::memory_order_release);
  s_cached_pid.store(0, std::memory_order_relaxed);
  s_last_ms.store(0, std::memory_order_relaxed);
}

void read_task_mem(int32_t hpid, uint64_t* vsize_out, uint64_t* rss_out, uint64_t* rss_peak_out,
                   statusmem::Counts* counts_out = nullptr) {
  const pid_t self_pid = hpid <= 0 ? getpid() : 0;
  uint64_t now_ms = 0;
  if (hpid <= 0) {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC_COARSE, &ts);
    now_ms = static_cast<uint64_t>(ts.tv_sec) * 1000ull + static_cast<uint64_t>(ts.tv_nsec) / 1000000ull;
    if (!s_cache_lock.test_and_set(std::memory_order_acquire)) {
      uint64_t prev = s_last_ms.load(std::memory_order_relaxed);
      if (s_cached_pid.load(std::memory_order_relaxed) == self_pid && prev && now_ms - prev < 50) {
        uint64_t rss = s_rss.load(std::memory_order_relaxed);
        uint64_t peak = s_rss_peak.load(std::memory_order_relaxed);
        uint64_t vsize = vm::mapped_bytes();
        if (vsize < rss) vsize = rss;
        *vsize_out = vsize;
        *rss_out = rss;
        *rss_peak_out = peak;
        if (counts_out) {
          const unsigned split = s_split.load(std::memory_order_relaxed);
          statusmem::Counts c;
          c.resident = rss;
          c.peak = peak;
          c.anon = s_anon.load(std::memory_order_relaxed);
          c.file = s_file.load(std::memory_order_relaxed);
          c.swap = s_swap.load(std::memory_order_relaxed);
          c.have_anon = (split & 1u) != 0;
          c.have_file = (split & 2u) != 0;
          c.have_swap = (split & 4u) != 0;
          *counts_out = c;
        }
        s_cache_lock.clear(std::memory_order_release);
        return;
      }
      s_cache_lock.clear(std::memory_order_release);
    }
  }
  uint64_t host_vsize = 0, rss = 0, hwm = 0;
  statusmem::Counts counts;
  char path[48];
  if (hpid > 0) path::format_proc_pid(path, sizeof path, hpid, "/status");
  else memcpy(path, "/proc/self/status", 18);
  int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd >= 0) {
    char buf[4096];
    size_t used = 0;
    while (used < sizeof buf - 1) {
      ssize_t n = read(fd, buf + used, sizeof buf - 1 - used);
      if (n < 0 && errno == EINTR) continue;
      if (n <= 0) break;
      used += static_cast<size_t>(n);
    }
    close(fd);
    buf[used] = '\0';
    counts = statusmem::read(buf);
    host_vsize = counts.vsize;
    hwm = counts.peak;
    rss = counts.resident;
  }
  if (!rss) {
    if (hpid > 0) path::format_proc_pid(path, sizeof path, hpid, "/statm");
    else memcpy(path, "/proc/self/statm", 17);
    int sfd = open(path, O_RDONLY | O_CLOEXEC);
    if (sfd >= 0) {
      char buf[128];
      ssize_t n = read(sfd, buf, sizeof buf - 1);
      close(sfd);
      if (n > 0) {
        buf[n] = '\0';
        char* p = buf;
        auto parse_u64 = [&]() -> uint64_t {
          while (*p == ' ' || *p == '\t') ++p;
          uint64_t v = 0;
          while (*p >= '0' && *p <= '9') v = v * 10 + static_cast<uint64_t>(*p++ - '0');
          return v;
        };
        uint64_t s_vm = parse_u64();
        uint64_t s_rs = parse_u64();
        uint64_t pg = host_page_size();
        if (!host_vsize && s_vm) host_vsize = s_vm * pg;
        if (s_rs) rss = s_rs * pg;
      }
    }
  }
  uint64_t peak = hwm > rss ? hwm : rss;
  counts.resident = rss;
  counts.peak = peak;
  uint64_t vsize = 0;
  if (hpid <= 0) {
    if (!s_cache_lock.test_and_set(std::memory_order_acquire)) {
      if (s_cached_pid.load(std::memory_order_relaxed) != self_pid) {
        s_rss_peak.store(peak, std::memory_order_relaxed);
      } else {
        uint64_t prev_peak = s_rss_peak.load(std::memory_order_relaxed);
        while (peak > prev_peak &&
               !s_rss_peak.compare_exchange_weak(prev_peak, peak, std::memory_order_relaxed)) {}
        if (prev_peak > peak) peak = prev_peak;
      }
      s_cached_pid.store(self_pid, std::memory_order_relaxed);
      s_rss.store(rss, std::memory_order_relaxed);
      s_anon.store(counts.anon, std::memory_order_relaxed);
      s_file.store(counts.file, std::memory_order_relaxed);
      s_swap.store(counts.swap, std::memory_order_relaxed);
      s_split.store((counts.have_anon ? 1u : 0u) | (counts.have_file ? 2u : 0u) |
                        (counts.have_swap ? 4u : 0u),
                    std::memory_order_relaxed);
      s_last_ms.store(now_ms, std::memory_order_relaxed);
      s_cache_lock.clear(std::memory_order_release);
    }
    vsize = vm::mapped_bytes();
    if (vsize < rss) vsize = rss;
  } else {
    const uint64_t reserved = vm::guest_hi() - vm::reserved_lo();
    vsize = host_vsize > reserved ? host_vsize - reserved : rss;
    if (vsize < rss) vsize = rss;
  }
  if (counts_out) *counts_out = counts;
  *vsize_out = vsize;
  *rss_out = rss;
  *rss_peak_out = peak;
}

uint32_t vm_stats(int32_t* out, uint32_t cap, bool* have_occupancy = nullptr) {
  uint32_t v[40] = {};
  unsigned occupancy = 0;
  FILE* f = fopen("/proc/meminfo", "re");
  if (f) {
    char line[128], key[32];
    unsigned long long kb = 0;
    while (fgets(line, sizeof line, f)) {
      if (sscanf(line, "%31s %llu", key, &kb) != 2) continue;
      uint32_t pages = static_cast<uint32_t>(kb / 16);
      if (!strcmp(key, "MemFree:")) { v[0] = pages; occupancy |= 1; }
      else if (!strcmp(key, "Active:")) { v[1] = pages; occupancy |= 2; }
      else if (!strcmp(key, "Inactive:")) { v[2] = pages; occupancy |= 4; }
      else if (!strcmp(key, "Unevictable:") || !strcmp(key, "SUnreclaim:") ||
               !strcmp(key, "KernelStack:") || !strcmp(key, "PageTables:")) v[3] += pages;
      else if (!strcmp(key, "Active(file):") || !strcmp(key, "Inactive(file):")) v[34] += pages;
      else if (!strcmp(key, "Active(anon):") || !strcmp(key, "Inactive(anon):")) v[35] += pages;
    }
    fclose(f);
  }
  if (have_occupancy) *have_occupancy = occupancy == 7;
  uint32_t n = cap < 40 ? cap : 40;
  memcpy(out, v, n * 4);
  return n;
}

uint32_t vm_stats_legacy(int32_t* out, uint32_t cap) {
  constexpr uint32_t kRev0 = 12, kRev1 = 14, kRev2 = 15;
  if (cap < kRev0) return 0;
  int32_t native[40];
  bool have_occupancy = false;
  vm_stats(native, 40, &have_occupancy);
  if (!have_occupancy) return 0;
  const uint32_t n = cap >= kRev2 ? kRev2 : cap >= kRev1 ? kRev1 : kRev0;
  memcpy(out, native, 4 * sizeof *out);
  memset(out + 4, 0, (n - 4) * sizeof *out);
  return n;
}

uint32_t vm_stats_revised64(int32_t* out, uint32_t cap) {
  constexpr uint32_t kRev0 = 24, kRev1 = 38, kRev2 = 40;
  if (cap < kRev0) return 0;
  int32_t snapshot[kRev2];
  bool have_occupancy = false;
  vm_stats(snapshot, kRev2, &have_occupancy);
  if (!have_occupancy) return 0;
  const uint32_t n = cap >= kRev2 ? kRev2 : cap >= kRev1 ? kRev1 : kRev0;
  memcpy(out, snapshot, n * sizeof *out);
  return n;
}

uint32_t host_info(int32_t flavor, int32_t* out, uint32_t cap) {
  switch (flavor) {
    case 1: {
      int32_t v[12] = {ncpu(), ncpu(), static_cast<int32_t>(memsize() > 0x80000000ull ? 0x80000000u : memsize()),
                       0x0100000C, static_cast<int32_t>(identity::get().cpu_subtype), 0, ncpu(), ncpu(), ncpu(),
                       ncpu(), 0, 0};
      uint64_t mm = memsize();
      memcpy(&v[10], &mm, 8);
      uint32_t n = cap < 12 ? cap : 12;
      memcpy(out, v, n * 4);
      return n;
    }
    case 3: {
      if (cap < 2) return 0;
      int32_t v[2] = {1, 1};
      memcpy(out, v, 8);
      return 2;
    }
    case 5: {
      int32_t v[8] = {80, 80, 64, 31, 0, 0, 0, 79};
      uint32_t n = cap < 8 ? cap : 8;
      memcpy(out, v, n * 4);
      return n;
    }
    case 11: {
      if (cap < 1) return 0;
      out[0] = 0;
      return 1;
    }
    case 12: {
      if (cap < 2) return 0;
      out[0] = 0x0100000C;
      out[1] = static_cast<int32_t>(identity::get().cpu_subtype);
      return 2;
    }
    default: {
      uint32_t n = cap > 64 ? 64 : cap;
      memset(out, 0, n * 4);
      ILOG(kMissing, "host_info flavor %d: zeroes", flavor);
      return n;
    }
  }
}

uint32_t host_statistics(int32_t flavor, int32_t* out, uint32_t cap) {
  switch (flavor) {
    case 1: {
      if (cap < 6) return 0;
      struct sysinfo si{};
      sysinfo(&si);
      const int64_t cpus = ncpu();
      for (int i = 0; i < 3; ++i) {
        const int64_t load = static_cast<int64_t>(si.loads[i]) * 1000 >> SI_LOAD_SHIFT;
        out[i] = static_cast<int32_t>(load);
        out[3 + i] = static_cast<int32_t>(load <= cpus * 1000 ? cpus * 1000 - load
                                                             : cpus * 1000 * 1000 / (load + 1000));
      }
      return 6;
    }
    case 3: {
      if (cap < 4) return 0;
      const int cpus = ncpu();
      std::vector<uint32_t> ticks(cpus * 4, 0);
      processor_load(ticks.data(), cpus);
      uint32_t sum[4] = {};
      for (int i = 0; i < cpus * 4; ++i) sum[i % 4] += ticks[i];
      memcpy(out, sum, sizeof sum);
      return 4;
    }
    default: {
      uint32_t n = cap > 64 ? 64 : cap;
      memset(out, 0, n * 4);
      ILOG(kMissing, "host_statistics flavor %d: zeroes", flavor);
      return n;
    }
  }
}

uint64_t limit_bytes_remaining_for_rss(uint64_t rss) {
  const uint64_t limit = task_limit_bytes();
  uint64_t remaining = limit > rss ? limit - rss : 0;
  const auto pressure = proc::memory_pressure();
  if (pressure.incomplete || pressure.level < 25) {
    uint64_t host_avail = 0;
    if (proc::host_mem_available_bytes(&host_avail) && host_avail < remaining) remaining = host_avail;
  }
  return remaining;
}

uint64_t task_min_address(int32_t pid) {
  if (vm::reserved_lo() == vm::kGuestLo) return vm::kGuestLo;
  if (pid <= 0 || pid == proc::self_pid()) return vm::guest_lo();
  proc::ExecImage image;
  if (!proc::image_of(pid, nullptr, 0, &image) || !image.min_address) return vm::kGuestLo;
  return image.min_address;
}

bool task_range_in_guest(int32_t pid, uint64_t addr, uint64_t size) {
  if (addr >= vm::kGuestLo) return vm::range_in_guest(addr, size);
  return vm::range_in_guest_from(addr, size, task_min_address(pid));
}

uint32_t task_info(int32_t pid, int32_t flavor, int32_t* out, uint32_t cap) {
  memset(out, 0, cap * 4);
  switch (flavor) {
    case 1: case 21: case 26: {
      int hp = proc::host_pid_of(pid);
      if (hp <= 0) return 0;
      uint8_t counters[96] = {};
      trap::task_counters(hp, counters, false);
      uint32_t count = flavor == 1 ? 8 : flavor == 21 ? 12 : 26;
      if (count > cap) count = cap;
      memcpy(out, counters + 16, count < 4 ? count * 4 : 16);
      if (flavor == 1 && count >= 8)
        memcpy(out + 4, counters + 16, 16);
      if (flavor == 26 && count >= 22) {
        uint64_t u = 0, s = 0;
        memcpy(&u, counters + 16, 8);
        memcpy(&s, counters + 24, 8);
        uint64_t energy = (u + s) * 40;
        memcpy(out + 20, &energy, 8);
      }
      return count;
    }
    case 2:
      return cap < 8 ? cap : 8;
    case 7:
      return cap < 8 ? 0 : 8;
    case 16:
      return cap < 4 ? 0 : 4;
    case 3: {
      rusage ru{};
      if (pid <= 0 || pid == proc::self_pid()) getrusage(RUSAGE_SELF, &ru);
      int32_t v[4] = {static_cast<int32_t>(ru.ru_utime.tv_sec), static_cast<int32_t>(ru.ru_utime.tv_usec),
                      static_cast<int32_t>(ru.ru_stime.tv_sec), static_cast<int32_t>(ru.ru_stime.tv_usec)};
      uint32_t n = cap < 4 ? cap : 4;
      memcpy(out, v, n * 4);
      return n;
    }
    case 4:
    case 5:
    case 18: {
      int32_t hpid = (pid > 0 && pid != proc::self_pid()) ? proc::host_pid_of(pid) : 0;
      uint64_t vsize = 0, rss = 0, rss_peak = 0;
      read_task_mem(hpid, &vsize, &rss, &rss_peak);
      rusage ru{};
      if (hpid <= 0) getrusage(RUSAGE_SELF, &ru);
      uint8_t raw[40] = {};
      uint32_t zero = 0, policy = 1;
      int32_t ut[2] = {static_cast<int32_t>(ru.ru_utime.tv_sec), static_cast<int32_t>(ru.ru_utime.tv_usec)};
      int32_t st[2] = {static_cast<int32_t>(ru.ru_stime.tv_sec), static_cast<int32_t>(ru.ru_stime.tv_usec)};
      if (flavor == 4) {
        uint32_t v32 = vsize > 0xffffffffull ? 0xffffffffu : static_cast<uint32_t>(vsize);
        uint32_t r32 = rss > 0xffffffffull ? 0xffffffffu : static_cast<uint32_t>(rss);
        memcpy(raw + 0, &zero, 4);
        memcpy(raw + 4, &v32, 4);
        memcpy(raw + 8, &r32, 4);
        memcpy(raw + 12, ut, 8);
        memcpy(raw + 20, st, 8);
        memcpy(raw + 28, &policy, 4);
        uint32_t n = cap < 8 ? cap : 8;
        memcpy(out, raw, n * 4);
        return n;
      }
      memcpy(raw + 0, &zero, 4);
      memcpy(raw + 4, &vsize, 8);
      memcpy(raw + 12, &rss, 8);
      memcpy(raw + 20, ut, 8);
      memcpy(raw + 28, st, 8);
      memcpy(raw + 36, &policy, 4);
      uint32_t n = cap < 10 ? cap : 10;
      memcpy(out, raw, n * 4);
      return n;
    }
    case 13: {
      if (cap < 2) return 0;
      proc::Cred cr{};
      if (pid < 0 || !proc::cred_of_pid(pid, &cr)) return 0;
      out[0] = static_cast<int32_t>(cr.euid);
      out[1] = static_cast<int32_t>(cr.egid);
      return 2;
    }
    case 14:
      return 0;
    case 19: {
      proc::ExecImage image;
      if (cap < 16 || !proc::image_of(pid, nullptr, 0, &image)) return 0;
      memcpy(out, image.uuid, sizeof image.uuid);
      return 16;
    }
    case 15: {
      if (cap < 8) return 0;
      proc::Cred cr{};
      if (pid < 0 || !proc::cred_of_pid(pid, &cr)) return 0;
      auto audit = trap::audit_identity_of_pid(pid);
      int32_t v[8] = {audit.auid, static_cast<int32_t>(cr.euid), static_cast<int32_t>(cr.egid),
                      static_cast<int32_t>(cr.ruid), static_cast<int32_t>(cr.rgid), pid, audit.asid, 1};
      memcpy(out, v, 32);
      return 8;
    }
    case 17: {
      uint64_t addr = 0, size = 0;
      if (pid < 0 || !proc::dyld_info_of_pid(pid, &addr, &size)) return 0;
      if (cap < 4) return 0;
      memcpy(out, &addr, 8);
      memcpy(out + 2, &size, 8);
      if (cap == 4) return 4;
      int32_t format = 1;
      memcpy(out + 4, &format, 4);
      return 5;
    }
    case 25:
      return cap < 8 ? 0 : 8;
    case 20: {
      int32_t hpid = (pid > 0 && pid != proc::self_pid()) ? proc::host_pid_of(pid) : 0;
      uint64_t vsize = 0, rss = 0, rss_peak = 0;
      read_task_mem(hpid, &vsize, &rss, &rss_peak);
      rusage ru{};
      if (hpid <= 0) getrusage(RUSAGE_SELF, &ru);
      uint8_t raw[48] = {};
      memcpy(raw + 0, &vsize, 8);
      memcpy(raw + 8, &rss, 8);
      memcpy(raw + 16, &rss_peak, 8);
      int32_t ut[2] = {static_cast<int32_t>(ru.ru_utime.tv_sec), static_cast<int32_t>(ru.ru_utime.tv_usec)};
      int32_t st[2] = {static_cast<int32_t>(ru.ru_stime.tv_sec), static_cast<int32_t>(ru.ru_stime.tv_usec)};
      memcpy(raw + 24, ut, 8);
      memcpy(raw + 32, st, 8);
      int32_t policy = 1;
      memcpy(raw + 40, &policy, 4);
      uint32_t n = cap < 12 ? cap : 12;
      memcpy(out, raw, n * 4);
      return n;
    }
    case 22: case 23: {
      int32_t hpid = (pid > 0 && pid != proc::self_pid()) ? proc::host_pid_of(pid) : 0;
      uint64_t vsize = 0, rss = 0, rss_peak = 0;
      statusmem::Counts mem{};
      read_task_mem(hpid, &vsize, &rss, &rss_peak, &mem);
      uint64_t remaining = limit_bytes_remaining_for_rss(rss);
      uint8_t raw[372] = {};
      auto put64 = [&](size_t off, uint64_t val) { memcpy(raw + off, &val, 8); };
      auto put32 = [&](size_t off, uint32_t val) { memcpy(raw + off, &val, 4); };
      put64(0, vsize);
      put32(8, 256);
      put32(12, vm::kPage);
      put64(16, rss);
      put64(24, rss_peak);
      const uint64_t internal = statusmem::internal_bytes(mem);
      const uint64_t external = statusmem::external_bytes(mem);
      const uint64_t footprint = statusmem::footprint_bytes(mem);
      put64(48, internal);
      put64(56, statusmem::peak_at_least(rss_peak, internal));
      put64(64, external);
      put64(72, statusmem::peak_at_least(0, external));
      put64(144, footprint);
      put64(152, task_min_address(pid));
      put64(160, vm::guest_hi());
      put64(168, statusmem::peak_at_least(rss_peak, footprint));
      put64(336, remaining);
      uint32_t n = cap < 93 ? cap : 93;
      memcpy(out, raw, n * 4);
      return n;
    }
    case 28: {
      if (cap < 1) return 0;
      out[0] = 0x3;
      return 1;
    }
    default:
      ILOG(kMissing, "task_info flavor %d: zeroes", flavor);
      return cap > 128 ? 128 : cap;
  }
}

uint32_t resident_pages(uint64_t lo, uint64_t hi, uint64_t scan_limit) {
  long host_page = sysconf(_SC_PAGESIZE);
  if (host_page > 0 && vm::kPage >= static_cast<uint64_t>(host_page)) {
    uint64_t per = vm::kPage / static_cast<uint64_t>(host_page);
    uint64_t scan_lo = vm::round_down(lo);
    uint64_t scan_hi = vm::round_up(hi);
    if (scan_hi > scan_lo && scan_hi - scan_lo > scan_limit) scan_hi = scan_lo + scan_limit;
    uint32_t resident = 0;
    unsigned char vec[1024];
    uint64_t chunk_bytes = ((sizeof vec / per) * per) * static_cast<uint64_t>(host_page);
    for (uint64_t cur = scan_lo; cur < scan_hi; cur += chunk_bytes) {
      size_t len = static_cast<size_t>(std::min(chunk_bytes, scan_hi - cur));
      if (::mincore(reinterpret_cast<void*>(cur), len, vec) != 0) break;
      size_t hpages = len / static_cast<size_t>(host_page);
      for (size_t i = 0; i + per <= hpages; i += per) {
        bool in = false;
        for (uint64_t k = 0; k < per; ++k) in |= (vec[i + k] & 1) != 0;
        if (in) ++resident;
      }
    }
    return resident;
  }
  return 0;
}

}

uint64_t task_limit_bytes() { return std::max<uint64_t>(memsize() / 2, 1536ull << 20); }

uint64_t self_limit_bytes_remaining() {
  uint64_t vsize = 0, rss = 0, rss_peak = 0;
  read_task_mem(0, &vsize, &rss, &rss_peak);
  return limit_bytes_remaining_for_rss(rss);
}

bool parse(Request& rq) {
  if (rq.size < 24) return false;
  const uint8_t* p = rq.body;
  const uint8_t* end = p + (rq.size - 24);
  if (rq.bits & MACH_MSGH_BITS_COMPLEX) {
    if (end - p < 4) return false;
    uint32_t count;
    memcpy(&count, p, 4);
    p += 4;
    if (count > 64) return false;
    for (uint32_t i = 0; i < count; ++i) {
      if (end - p < 12) return false;
      uint8_t type = p[11];
      if (type == 0 ) {
        if (rq.nports < 8) {
          memcpy(&rq.ports[rq.nports], p, 4);
          rq.port_disps[rq.nports] = p[10];
          ++rq.nports;
        }
        p += 12;
      } else {
        if (end - p < 16) return false;
        p += 16;
      }
    }
  }
  rq.data = end - p >= 8 ? p + 8 : end;
  rq.data_size = static_cast<uint32_t>(end - rq.data);
  return true;
}

Kobj kobject(uint32_t name) { return ipc::kobject_of(name); }

uint64_t serve(trap::Ctx& c, Kobj kind, const Request& rq, uint8_t* out, uint32_t cap,
               uint32_t* out_size, uint64_t* reply_notifier) {
  Reply r(rq, out, cap);
  uint32_t& n = *out_size;
  auto resolve_task = [&]() -> int {
    if (kind == Kobj::kTask) return static_cast<int>(rq.kobj_data);
    if (kind == Kobj::kTaskInfo) {
      int32_t want_pid = static_cast<int32_t>(rq.kobj_data >> 32);
      int want_task = static_cast<int>(static_cast<uint32_t>(rq.kobj_data));
      return (want_pid > 0 && proc::task_of_pid(want_pid) == want_task &&
              ipc::pid_of_task(want_task) == want_pid)
                 ? want_task
                 : -1;
    }
    return -1;
  };
  auto require_task = [&]() -> int {
    const int t = resolve_task();
    if (t < 0) n = r.simple(KERN_INVALID_ARGUMENT);
    return t;
  };
  if ((kind == Kobj::kTaskInfo && rq.id != gen::MIG_task_info_from_user &&
       rq.id != gen::MIG_mach_port_space_basic_info && rq.id != gen::MIG_mach_vm_region_recurse &&
       rq.id != gen::MIG_mach_vm_deferred_reclamation_buffer_query) ||
      (kind == Kobj::kProcessorSet && rq.id != gen::MIG_processor_set_statistics)) {
    n = r.simple(MIG_BAD_ID);
    return 0;
  }
  int32_t buf[128];
  if (kind == Kobj::kTaskName && rq.id != gen::MIG_task_info_from_user &&
      rq.id != gen::MIG_mach_port_extract_right) {
    n = r.simple(KERN_INVALID_ARGUMENT);
    return 0;
  }
  switch (rq.id) {
    case gen::MIG_host_processor_sets: {
      if ((kind != Kobj::kHost && kind != Kobj::kHostPriv) ||
          (identity::ios() && proc::cred().euid != 0)) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      static thread_local uint32_t name;
      name = ipc::kobject_port(Kobj::kProcessorSet, 0);
      uint32_t one = 1;
      n = r.ool_ports(&name, one, MACH_MSG_TYPE_MOVE_SEND, &one, 4);
      return 0;
    }
    case gen::MIG_processor_set_statistics: {
      if (kind != Kobj::kProcessorSet || rq.data_size < 8 ||
          arg<int32_t>(rq, 0) != 4 || arg<uint32_t>(rq, 4) < 4) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      uint32_t load[5] = {4};
      ipc::processor_set_counts(load[1], load[2]);
      n = r.simple(KERN_SUCCESS, load, sizeof load);
      return 0;
    }
    case gen::MIG_mach_port_space_basic_info: {
      if (kind != Kobj::kTask && kind != Kobj::kTaskInfo) {
        n = r.simple(MIG_BAD_ID);
        return 0;
      }
      int task = resolve_task();
      if (task < 0 || (task != ipc::current_task() && proc::cred().euid != 0)) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      uint32_t info[6] = {};
      if (!ipc::port_space_basic_info(task, info[1], info[3])) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      n = r.simple(KERN_SUCCESS, info, sizeof info);
      return 0;
    }
    case gen::MIG_host_processor_info: {
      if (rq.data_size < 4) { n = r.simple(KERN_INVALID_ARGUMENT); return 0; }
      int32_t flavor = arg<int32_t>(rq, 0);
      int count = ncpu();
      if (count <= 0 || (flavor != 1 && flavor != 2)) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      static thread_local std::vector<uint32_t> words;
      if (flavor == 1) {
        words.clear();
        for (int i = 0; i < count; ++i)
          words.insert(words.end(), {0x0100000c, identity::get().cpu_subtype, 1, uint32_t(i), uint32_t(i == 0)});
      } else {
        words.assign(count * 4, 0);
        processor_load(words.data(), count);
      }
      ReplySpec sp;
      sp.has_ool = true;
      sp.ool = words.data();
      sp.ool_len = words.size() * sizeof(uint32_t);
      sp.u32(count);
      sp.u32(words.size());
      n = r.spec(sp);
      return 0;
    }
    case gen::MIG_host_info: case gen::MIG_host_statistics64_from_user: case gen::MIG_host_statistics_from_user: {
      if ((rq.bits & MACH_MSGH_BITS_COMPLEX) || rq.data_size != 8) {
        n = r.simple(-304 );
        return 0;
      }
      int32_t flavor = arg<int32_t>(rq, 0);
      uint32_t cnt = arg<uint32_t>(rq, 4);
      if (cnt > 128) cnt = 128;
      uint32_t got;
      if (rq.id != gen::MIG_host_info && flavor == 2 ) {
        got = vm_stats_legacy(buf, cnt);
      } else if (rq.id == gen::MIG_host_statistics64_from_user && flavor == 4 ) {
        got = vm_stats_revised64(buf, cnt);
      } else if ((rq.id == gen::MIG_host_info && flavor == 2) ||
                 (rq.id == gen::MIG_host_statistics_from_user && flavor == 4)) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      } else if (rq.id == gen::MIG_host_info) {
        got = host_info(flavor, buf, cnt);
      } else {
        got = host_statistics(flavor, buf, cnt);
      }
      if (!got && rq.id != gen::MIG_host_info && flavor >= 1 && flavor <= 4) {
        n = r.simple(KERN_FAILURE);
        return 0;
      }
      if (!got && rq.id == gen::MIG_host_info && (flavor == 3 || flavor == 11 || flavor == 12)) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      uint8_t payload[4 + 128 * 4];
      memcpy(payload, &got, 4);
      memcpy(payload + 4, buf, got * 4);
      n = r.simple(KERN_SUCCESS, payload, 4 + got * 4);
      return 0;
    }
    case gen::MIG_host_page_size: {
      uint64_t ps = 16384;
      n = r.simple(KERN_SUCCESS, &ps, 8);
      return 0;
    }
    case gen::MIG_host_get_clock_service: {
      uint32_t name = ipc::kClockName, disp = MACH_MSG_TYPE_COPY_SEND;
      int32_t id = arg<int32_t>(rq, 0);
      if (id == 1 ) {
        name = ipc::calendar_clock_port();
        disp = MACH_MSG_TYPE_MOVE_SEND;
      }
      n = id == 0 || id == 1 ? r.ports(&name, &disp, 1) : r.simple(KERN_INVALID_ARGUMENT);
      return 0;
    }
    case gen::MIG_host_get_special_port_from_user: {
      uint32_t name = 0, disp = MACH_MSG_TYPE_MOVE_SEND;
      int which = arg<int32_t>(rq, 4);
      int kr = 0;
      if (which == 3) name = ipc::io_main_port();
      else kr = ipc::host_special_get(which, &name);
      n = kr ? r.simple(kr) : r.ports(&name, &disp, 1);
      return 0;
    }
    case gen::MIG_task_get_special_port_from_user: {
      const int target_task = require_task();
      if (target_task < 0) return 0;
      uint32_t name = 0, disp = MACH_MSG_TYPE_MOVE_SEND;
      int kr = ipc::special_port_get(target_task, arg<int32_t>(rq, 0), &name);
      ILOG(kTrap, "  task_get_special_port task %d which %d -> kr %d name %#x", target_task,
           arg<int32_t>(rq, 0), kr, name);
      n = kr ? r.simple(kr) : r.ports(&name, &disp, 1);
      return 0;
    }
    case gen::MIG_task_set_special_port_from_user: {
      const int target_task = require_task();
      if (target_task < 0) return 0;
      uint32_t name = rq.nports ? rq.ports[0] : 0;
      ILOG(kLoad, "task_set_special_port task %d which %d name %#x", target_task,
           arg<int32_t>(rq, 0), name);
      n = r.simple(ipc::special_port_set(target_task, arg<int32_t>(rq, 0), name));
      return 0;
    }
    case gen::MIG_task_threads_from_user: {
      if (kind != Kobj::kTask || static_cast<int>(rq.kobj_data) != ipc::current_task()) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      constexpr uint32_t kMaxThreads = 1024;
      static thread_local uint32_t names[kMaxThreads];
      static thread_local LiveThread live[kMaxThreads];
      uint32_t count = 0;
      uint32_t found = live_threads(live, kMaxThreads);
      for (uint32_t i = 0; i < found; ++i) {
        uint32_t name = ipc::kobject_copyout_send(live[i].key, Kobj::kThread);
        if (name) names[count++] = name;
      }
      ILOG(kTrap, "  task_threads task %llu -> %u of %u threads", (unsigned long long)rq.kobj_data, count, found);
      n = r.ool_ports(names, count, MACH_MSG_TYPE_MOVE_SEND, &count, 4);
      return 0;
    }
    case gen::MIG_thread_create_running_from_user: {
      if (kind != Kobj::kTask) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      if (static_cast<int>(rq.kobj_data) != ipc::current_task()) {
        ILOG(kMissing, "thread_create_running in another task");
        n = r.simple(5 );
        return 0;
      }
      uint32_t flavor = rq.data_size >= 8 ? arg<uint32_t>(rq, 0) : 0;
      uint32_t count = rq.data_size >= 8 ? arg<uint32_t>(rq, 4) : 0;
      if (count > 1296 || rq.data_size < 8 + 4ull * count) {
        n = r.simple(-304 );
        return 0;
      }
      constexpr uint32_t kWords = sizeof(threads::GuestState) / 4;
      uint32_t head = flavor == 1 ? 2 : 0;
      if ((flavor != 6 && flavor != 1) || count < head + kWords ||
          (head && (arg<uint32_t>(rq, 8) != 6 || arg<uint32_t>(rq, 12) != kWords))) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      threads::GuestState st;
      memcpy(&st, rq.data + 8 + 4 * head, sizeof st);
      uint32_t name = ipc::kobject_port(Kobj::kThread, 0);
      if (int err = threads::spawn_state(st, name)) {
        logf("ikernel: thread_create_running: %s", strerror(err));
        ipc::kobject_destroy(name);
        ipc::port_deallocate(name);
        n = r.simple(6 );
        return 0;
      }
      ILOG(kTrap, "  thread_create_running: port %#x pc %#llx sp %#llx", name,
           (unsigned long long)st.pc, (unsigned long long)st.sp);
      uint32_t disp = MACH_MSG_TYPE_MOVE_SEND;
      n = r.ports(&name, &disp, 1);
      return 0;
    }
    case gen::MIG_task_info_from_user: {
      if ((rq.bits & MACH_MSGH_BITS_COMPLEX) || rq.data_size != 8) {
        n = r.simple(-304 );
        return 0;
      }
      if (kind != Kobj::kTask && kind != Kobj::kTaskName && kind != Kobj::kTaskInfo) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      int32_t flavor = arg<int32_t>(rq, 0);
      if (flavor == 17 && kind == Kobj::kTaskName) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      uint32_t cnt = arg<uint32_t>(rq, 4);
      if (cnt > 128) cnt = 128;
      int32_t pid = rq.kobj_pid;
      if (kind == Kobj::kTaskInfo) {
        if (resolve_task() < 0) {
          n = r.simple(KERN_INVALID_ARGUMENT);
          return 0;
        }
        pid = static_cast<int32_t>(rq.kobj_data >> 32);
      }
      if (flavor == 24) {
        n = r.simple(KERN_NOT_SUPPORTED);
        return 0;
      }
      uint32_t got = task_info(pid, flavor, buf, cnt);
      if (!got) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      uint8_t payload[4 + 128 * 4];
      memcpy(payload, &got, 4);
      memcpy(payload + 4, buf, got * 4);
      n = r.simple(KERN_SUCCESS, payload, 4 + got * 4);
      return 0;
    }
    case gen::MIG_mach_voucher_attr_command: {
      if (kind != Kobj::kVoucher) break;
      uint32_t key = arg<uint32_t>(rq, 0), command = arg<uint32_t>(rq, 4), in_count = arg<uint32_t>(rq, 8);
      uint32_t out_cap = in_count <= 4096 ? arg<uint32_t>(rq, 12 + ((in_count + 3) & ~3u)) : 0;
      if (key != 3 || (command != 3 && command != 4) || out_cap < 4) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      uint32_t val = command == 3 ? static_cast<uint32_t>(rq.kobj_data) : 1u;
      uint32_t payload[2] = {4, val};
      n = r.simple(KERN_SUCCESS, payload, 8);
      return 0;
    }
    case gen::MIG_semaphore_destroy:
      n = r.simple(rq.nports ? static_cast<int>(ipc::semaphore_destroy(rq.ports[0])) : KERN_INVALID_ARGUMENT);
      return 0;
    case gen::MIG_semaphore_create: {
      int32_t policy = arg<int32_t>(rq, 0), value = arg<int32_t>(rq, 4);
      if (value < 0 || (policy & ~6)) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      uint32_t name = ipc::semaphore_create(value), disp = MACH_MSG_TYPE_MOVE_SEND;
      n = r.ports(&name, &disp, 1);
      return 0;
    }
    case gen::MIG_mach_eventlink_create: {
      if (kind != Kobj::kTask || (arg<uint32_t>(rq, 0) & 2)) {
        n = r.simple(KERN_NOT_SUPPORTED);
        return 0;
      }
      uint32_t names[2], disp[2] = {MACH_MSG_TYPE_MOVE_SEND, MACH_MSG_TYPE_MOVE_SEND};
      ipc::eventlink_create(names);
      n = r.ports(names, disp, 2);
      return 0;
    }
    case gen::MIG_task_create_identity_token: {
      const int t = static_cast<int>(rq.kobj_data);
      const int32_t pid = ipc::pid_of_task(t);
      if (kind != Kobj::kTask || pid < 0) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      uint32_t name = ipc::kobject_port(Kobj::kTaskIdentityToken, static_cast<uint64_t>(pid) << 32 | static_cast<uint32_t>(t)),
               disp = MACH_MSG_TYPE_MOVE_SEND;
      n = r.ports(&name, &disp, 1);
      return 0;
    }
    case gen::MIG_task_identity_token_get_task_port: {
      if (kind != Kobj::kTaskIdentityToken) break;
      const int t = static_cast<int>(static_cast<uint32_t>(rq.kobj_data));
      uint32_t name = ipc::task_port_name(t, static_cast<int32_t>(rq.kobj_data >> 32)), disp = MACH_MSG_TYPE_MOVE_SEND;
      n = name ? r.ports(&name, &disp, 1) : r.simple(KERN_INVALID_ARGUMENT);
      return 0;
    }
    case gen::MIG_mach_eventlink_destroy:
      if (kind != Kobj::kEventlink) break;
      n = r.simple(static_cast<int>(ipc::eventlink_destroy(rq.remote)));
      return 0;
    case gen::MIG_mach_eventlink_associate:
      if (kind != Kobj::kEventlink) break;
      n = r.simple(static_cast<int>(ipc::eventlink_associate(
          rq.remote, rq.size >= 84 && (arg<uint32_t>(rq, 32) & 1) ? ipc::kEventlinkOnWait : ipc::kEventlinkThread)));
      return 0;
    case gen::MIG_mach_eventlink_disassociate:
      if (kind != Kobj::kEventlink) break;
      n = r.simple(static_cast<int>(ipc::eventlink_associate(rq.remote, ipc::kEventlinkNoThread)));
      return 0;
    case gen::MIG_mach_vm_allocate: {
      uint64_t addr = arg<uint64_t>(rq, 0);
      int kr = vm::map_anon(&addr, arg<uint64_t>(rq, 8), 0, arg<uint32_t>(rq, 16), 3);
      n = kr ? r.simple(kr) : r.simple(KERN_SUCCESS, &addr, 8);
      return 0;
    }
    case gen::MIG_mach_vm_deallocate:
      n = r.simple(vm::deallocate(arg<uint64_t>(rq, 0), arg<uint64_t>(rq, 8)));
      return 0;
    case gen::MIG_mach_vm_protect:
      n = r.simple(arg<int32_t>(rq, 16) ? KERN_SUCCESS
                                        : vm::protect(arg<uint64_t>(rq, 0), arg<uint64_t>(rq, 8), arg<int32_t>(rq, 20) & 7));
      return 0;
    case gen::MIG_mach_ports_lookup: {
      const int target_task = require_task();
      if (target_task < 0) return 0;
      uint32_t names[3] = {0, 0, 0}, disp[3] = {MACH_MSG_TYPE_MOVE_SEND, MACH_MSG_TYPE_MOVE_SEND, MACH_MSG_TYPE_MOVE_SEND};
      for (int k = 0; k < 3; ++k) ipc::registered_get(target_task, k, &names[k]);
      n = r.ports(names, disp, 3);
      return 0;
    }
    case gen::MIG_host_get_io_main: {
      uint32_t name = ipc::io_main_port(), disp = MACH_MSG_TYPE_MOVE_SEND;
      n = r.ports(&name, &disp, 1);
      return 0;
    }
    case gen::MIG_host_get_exception_ports:
    case gen::MIG_task_get_exception_ports_from_user:
    case gen::MIG_thread_get_exception_ports_from_user:
    case gen::MIG_host_set_exception_ports:
    case gen::MIG_task_set_exception_ports:
    case gen::MIG_thread_set_exception_ports:
    case gen::MIG_host_swap_exception_ports:
    case gen::MIG_task_swap_exception_ports:
    case gen::MIG_thread_swap_exception_ports: {
      const bool is_get = rq.id == gen::MIG_host_get_exception_ports ||
                          rq.id == gen::MIG_task_get_exception_ports_from_user ||
                          rq.id == gen::MIG_thread_get_exception_ports_from_user;
      const bool is_swap = rq.id == gen::MIG_host_swap_exception_ports ||
                           rq.id == gen::MIG_task_swap_exception_ports ||
                           rq.id == gen::MIG_thread_swap_exception_ports;
      const bool is_host = rq.id == gen::MIG_host_get_exception_ports ||
                           rq.id == gen::MIG_host_set_exception_ports ||
                           rq.id == gen::MIG_host_swap_exception_ports;
      const bool is_task = rq.id == gen::MIG_task_get_exception_ports_from_user ||
                           rq.id == gen::MIG_task_set_exception_ports ||
                           rq.id == gen::MIG_task_swap_exception_ports;
      if (is_get) {
        if ((rq.bits & MACH_MSGH_BITS_COMPLEX) || rq.size != 36 || rq.data_size != 4) {
          n = r.simple(-304 );
          return 0;
        }
      } else {
        uint32_t dcnt = 0;
        if (rq.size >= 28) memcpy(&dcnt, rq.body, 4);
        if (!(rq.bits & MACH_MSGH_BITS_COMPLEX) || rq.size != 60 || dcnt != 1 || rq.nports != 1 ||
            rq.data_size != 12) {
          n = r.simple(-304 );
          return 0;
        }
      }
      if (is_host) {
        if ((kind != Kobj::kHost && kind != Kobj::kHostPriv) || proc::cred().euid != 0) {
          n = r.simple(KERN_INVALID_ARGUMENT);
          return 0;
        }
      } else if (is_task) {
        if (kind != Kobj::kTask) {
          n = r.simple(16 );
          return 0;
        }
      } else if (kind != Kobj::kThread) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      const ipc::ExcTarget target =
          is_host ? ipc::ExcTarget::kHost : (is_task ? ipc::ExcTarget::kTask : ipc::ExcTarget::kThread);
      const uint64_t tid = is_host ? 0 : (is_task ? rq.kobj_data : rq.remote);
      const uint32_t mask = arg<uint32_t>(rq, 0);
      if (!is_get && !is_swap) {
        n = r.simple(ipc::exception_ports_set(target, tid, rq.kobj_pid, mask, rq.ports[0],
                                              arg<int32_t>(rq, 4), arg<int32_t>(rq, 8)));
        return 0;
      }
      ipc::ExceptionPorts ep{};
      int kr = is_get ? ipc::exception_ports_get(target, tid, rq.kobj_pid, mask, &ep)
                      : ipc::exception_ports_swap(target, tid, rq.kobj_pid, mask, rq.ports[0],
                                                  arg<int32_t>(rq, 4), arg<int32_t>(rq, 8), &ep);
      if (kr) {
        n = r.simple(kr);
        return 0;
      }
      uint32_t disp[ipc::kMaxExceptionPorts];
      for (auto& x : disp) x = MACH_MSG_TYPE_MOVE_SEND;
      uint32_t payload[1 + 3 * ipc::kMaxExceptionPorts] = {};
      payload[0] = ep.count;
      if (ep.count) {
        memcpy(payload + 1, ep.masks, 4 * ep.count);
        memcpy(payload + 1 + ep.count, ep.behaviors, 4 * ep.count);
        memcpy(payload + 1 + 2 * ep.count, ep.flavors, 4 * ep.count);
      }
      n = r.ports(ep.ports, disp, ipc::kMaxExceptionPorts, payload, 4 * (1 + 3 * ep.count));
      return 0;
    }
    case gen::MIG_host_set_special_port_from_user:
      n = r.simple(ipc::host_special_set(arg<int32_t>(rq, 0), rq.nports ? rq.ports[0] : 0));
      return 0;
    case gen::MIG_mach_ports_register: {
      const int target_task = require_task();
      if (target_task < 0) return 0;
      for (uint32_t k = 0; k < 3 && k < rq.nports; ++k)
        ipc::registered_set(target_task, static_cast<int>(k), rq.ports[k]);
      n = r.simple(KERN_SUCCESS);
      return 0;
    }
    case gen::MIG_host_set_atm_diagnostic_flag:
      n = r.simple(KERN_SUCCESS);
      return 0;
    case 8000:
    case 8001:
      n = r.simple(KERN_SUCCESS);
      return 0;
    case gen::MIG_mach_port_is_connection_for_service: {
      uint64_t policy = 0;
      n = r.simple(KERN_SUCCESS, &policy, 8);
      return 0;
    }
    case gen::MIG_task_suspend:
    case gen::MIG_task_resume: {
      const int target_task = require_task();
      if (target_task < 0) return 0;
      n = r.simple(proc::task_suspend_resume(target_task, rq.id == gen::MIG_task_suspend));
      return 0;
    }
    case gen::MIG_mach_make_memory_entry:
    case gen::MIG__mach_make_memory_entry:
    case gen::MIG_mach_make_memory_entry_64: {
      uint64_t size = arg<uint64_t>(rq, 0), offset = arg<uint64_t>(rq, 8);
      uint32_t perm = arg<uint32_t>(rq, 16), name = 0;
      int kr = memobj::make_entry(&size, offset, perm, rq.nports ? rq.ports[0] : 0, &name);
      if (kr) {
        n = r.simple(kr);
      } else {
        uint32_t disp = MACH_MSG_TYPE_MOVE_SEND;
        n = r.ports(&name, &disp, 1, &size, 8);
      }
      return 0;
    }
    case gen::MIG_mach_memory_entry_ownership_from_user: {
      const int32_t tag = arg<int32_t>(rq, 0), flags = arg<int32_t>(rq, 4);
      if (flags & ~3) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      const int me = ipc::current_task();
      uint64_t od = 0;
      const Kobj owner = rq.nports ? ipc::kobject_of(rq.ports[0], &od) : Kobj::kNone;
      const bool other = (owner == Kobj::kTask && static_cast<int>(od) != me) ||
                         (owner == Kobj::kTaskIdentityToken &&
                          (static_cast<int>(static_cast<uint32_t>(od)) != me ||
                           static_cast<int32_t>(od >> 32) != ipc::pid_of_task(me)));
      char value[16];
      if ((other || tag == 2  || flags) &&
          !trap::entitlement(g_exe_path, "com.apple.private.memory.ownership_transfer", value, sizeof value)) {
        n = r.simple(8 );
        return 0;
      }
      const memobj::Ledger ledger =
          kind == Kobj::kMemEntry ? memobj::ledger_of(rq.kobj_data) : memobj::Ledger::kNone;
      const bool ok = tag >= -1 && tag <= 5 && ledger != memobj::Ledger::kNone &&
                      (tag != 0 || ledger == memobj::Ledger::kPurgeable);
      n = r.simple(ok ? KERN_SUCCESS : KERN_INVALID_ARGUMENT);
      return 0;
    }
    default:
      break;
  }
  if (rq.id >= 2800 && rq.id < 2900) {
    ReplySpec sp;
    if (rq.id == 2865 || rq.id == 2866) sp.method = r.method_buffer();
    if (iokit::serve(kind, rq, sp)) {
      *reply_notifier = sp.reply_notifier;
      n = r.spec(sp);
      return 0;
    }
  }
  switch (rq.id) {
    case gen::MIG_mach_vm_range_create:
      n = r.simple(KERN_SUCCESS);
      return 0;
    case gen::MIG_mach_vm_deferred_reclamation_buffer_allocate: {
      if (kind != Kobj::kTask || static_cast<int>(rq.kobj_data) != ipc::current_task()) {
        n = r.simple(16 );
        return 0;
      }
      if (rq.data_size < 8) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      uint64_t out[2] = {};
      int kr = vm::reclaim_allocate(arg<uint32_t>(rq, 0), arg<uint32_t>(rq, 4), &out[0], &out[1]);
      if (!kr) {
        uint64_t raddr = 0, rsize = 0;
        vm::reclaim_query(&raddr, &rsize);
        ipc::set_reclaim_buffer(raddr, rsize);
      }
      n = kr ? r.simple(kr) : r.simple(KERN_SUCCESS, out, sizeof out);
      return 0;
    }
    case gen::MIG_mach_vm_deferred_reclamation_buffer_flush: {
      if (kind != Kobj::kTask || static_cast<int>(rq.kobj_data) != ipc::current_task()) {
        n = r.simple(16 );
        return 0;
      }
      if (rq.data_size < 4) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      uint64_t out[2] = {};
      int kr = vm::reclaim_flush(arg<uint32_t>(rq, 0), &out[0], &out[1]);
      n = kr ? r.simple(kr) : r.simple(KERN_SUCCESS, out, sizeof out);
      return 0;
    }
    case gen::MIG_mach_vm_deferred_reclamation_buffer_resize: {
      if (kind != Kobj::kTask || static_cast<int>(rq.kobj_data) != ipc::current_task()) {
        n = r.simple(16 );
        return 0;
      }
      if (rq.data_size < 4) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      uint64_t out[2] = {};
      int kr = vm::reclaim_resize(arg<uint32_t>(rq, 0), &out[0], &out[1]);
      n = kr ? r.simple(kr) : r.simple(KERN_SUCCESS, out, sizeof out);
      return 0;
    }
    case gen::MIG_mach_vm_deferred_reclamation_buffer_query: {
      int target_task = resolve_task();
      if (target_task < 0) {
        n = r.simple(16 );
        return 0;
      }
      uint64_t out[2] = {};
      if (!ipc::get_reclaim_buffer(target_task, &out[0], &out[1])) {
        n = r.simple(16 );
        return 0;
      }
      n = r.simple(KERN_SUCCESS, out, sizeof out);
      return 0;
    }
    case gen::MIG_vm_inherit:
    case gen::MIG_vm_behavior_set:
    case gen::MIG_mach_vm_inherit:
    case gen::MIG_mach_vm_behavior_set:
      n = r.simple(KERN_SUCCESS);
      return 0;
    case gen::MIG_vm_map:
    case gen::MIG_vm_map_64:
    case gen::MIG_mach_vm_map: {
      uint64_t addr = arg<uint64_t>(rq, 0);
      uint64_t size = arg<uint64_t>(rq, 8), mask = arg<uint64_t>(rq, 16);
      uint32_t flags = arg<uint32_t>(rq, 24);
      int32_t cur = arg<int32_t>(rq, 40);
      const int target_task = require_task();
      if (target_task < 0) return 0;
      if (rq.nports && rq.ports[0]) {
        uint64_t idx = 0;
        if (ipc::kobject_of(rq.ports[0], &idx) != Kobj::kMemEntry) {
          ILOG(kMissing, "mach_vm_map of object %#x (not a memory entry)", rq.ports[0]);
          n = r.simple(KERN_INVALID_ARGUMENT);
          return 0;
        }
        const int given = memobj::entry_prot(idx);
        const int32_t max = arg<int32_t>(rq, 44);
        int want_max = max & 7;
        int want_cur = cur & 7 & want_max;
        if (want_cur & 4 ) want_cur |= 1 ;
        if (max & 0x40 ) want_max &= given;
        if (cur & 0x40 ) want_cur &= given;
        if ((want_cur | want_max) & ~given) {
          n = r.simple(17 );
          return 0;
        }
        want_cur |= memobj::kExactProt;
        idx = memobj::entry_index(idx);
        int kr = (target_task != ipc::current_task())
                     ? memobj::map_entry_remote(target_task, idx, &addr, size, mask, flags,
                                                arg<uint64_t>(rq, 28), arg<int32_t>(rq, 36) != 0, want_cur)
                     : memobj::map_entry(idx, &addr, size, mask, flags, arg<uint64_t>(rq, 28),
                                         arg<int32_t>(rq, 36) != 0, want_cur);
        n = kr ? r.simple(kr) : r.simple(KERN_SUCCESS, &addr, 8);
        return 0;
      }
      if (target_task != ipc::current_task()) {
        uint64_t msz = size;
        uint32_t mport = 0;
        int kr = memobj::make_entry(&msz, 0, static_cast<uint32_t>(cur & 7) | 0x020000u , 0, &mport);
        if (!kr) {
          uint64_t idx = 0;
          if (ipc::kobject_of(mport, &idx) == Kobj::kMemEntry)
            kr = memobj::map_entry_remote(target_task, memobj::entry_index(idx), &addr, size, mask, flags,
                                          0, false, cur & 7);
          else
            kr = KERN_INVALID_ARGUMENT;
          ipc::port_deallocate(mport);
        }
        n = kr ? r.simple(kr) : r.simple(KERN_SUCCESS, &addr, 8);
        return 0;
      }
      int kr = vm::map_anon(&addr, size, mask, flags, cur & 7);
      n = kr ? r.simple(kr) : r.simple(KERN_SUCCESS, &addr, 8);
      return 0;
    }
    case gen::MIG_vm_remap:
    case gen::MIG_mach_vm_remap:
    case gen::MIG_vm_remap_new:
    case gen::MIG_mach_vm_remap_new: {
      const bool is_new = rq.id == gen::MIG_mach_vm_remap_new || rq.id == gen::MIG_vm_remap_new;
      if (is_new) {
        uint32_t dcnt = 0;
        if (rq.size >= 28) memcpy(&dcnt, rq.body, 4);
        if (!(rq.bits & MACH_MSGH_BITS_COMPLEX) || rq.size != 100 || dcnt != 1 || rq.nports != 1 ||
            rq.data_size != 52) {
          n = r.simple(-304 );
          return 0;
        }
        if (kind != Kobj::kTask) {
          n = r.simple(16 );
          return 0;
        }
      }
      uint64_t addr = arg<uint64_t>(rq, 0), size = arg<uint64_t>(rq, 8), mask = arg<uint64_t>(rq, 16);
      uint32_t flags = arg<uint32_t>(rq, 24);
      uint64_t src = arg<uint64_t>(rq, 28);
      bool copy = arg<int32_t>(rq, 36) != 0;
      int cur = 0, max = 0;
      const int target_task = require_task();
      if (target_task < 0) return 0;
      if (is_new) {
        constexpr uint32_t kVmFlagsUserRemap = 0x00104069u;
        if (flags & ~kVmFlagsUserRemap) {
          n = r.simple(KERN_INVALID_ARGUMENT);
          return 0;
        }
        cur = arg<int32_t>(rq, 40);
        max = arg<int32_t>(rq, 44);
        uint32_t inherit = arg<uint32_t>(rq, 48);
        if ((cur & ~7) || (max & ~7) || (cur & ~max) || inherit > 2) {
          n = r.simple(KERN_INVALID_ARGUMENT);
          return 0;
        }
        if ((max & (PROT_WRITE | PROT_EXEC)) == (PROT_WRITE | PROT_EXEC)) {
          n = r.simple(2 );
          return 0;
        }
        uint64_t src_kdata = 0;
        Kobj src_kind = rq.ports[0] ? ipc::kobject_of(rq.ports[0], &src_kdata) : Kobj::kNone;
        const bool src_read_ok = copy || max == PROT_READ || max == PROT_NONE;
        const int self_task = ipc::current_task();
        const int32_t self_pid = ipc::pid_of_task(self_task);
        const bool src_is_self =
            (src_kind == Kobj::kTask && static_cast<int>(src_kdata) == self_task) ||
            (src_read_ok && src_kind == Kobj::kTaskInfo &&
             static_cast<int>(static_cast<uint32_t>(src_kdata)) == self_task &&
             static_cast<int32_t>(src_kdata >> 32) == self_pid);
        if (!src_is_self) {
          n = r.simple(KERN_INVALID_ARGUMENT);
          return 0;
        }
        if (target_task < 0 || rq.kobj_pid <= 0 || ipc::pid_of_task(target_task) != rq.kobj_pid) {
          n = r.simple(16 );
          return 0;
        }
      }
      int kr = (target_task != ipc::current_task())
                   ? memobj::remap_remote(target_task, &addr, size, mask, flags, src, copy, &cur,
                                          &max, is_new)
                   : memobj::remap(&addr, size, mask, flags, src, copy, &cur, &max, is_new);
      if (!kr && cur == 5  && target_task == ipc::current_task())
        isa_compat::note_copy(src, addr, size);
      if (kr) {
        n = r.simple(kr);
      } else {
        uint8_t out8[16];
        memcpy(out8, &addr, 8);
        memcpy(out8 + 8, &cur, 4);
        memcpy(out8 + 12, &max, 4);
        n = r.simple(KERN_SUCCESS, out8, 16);
      }
      return 0;
    }
    case gen::MIG_mach_vm_region_recurse:
    case gen::MIG_mach_vm_region: {
      uint64_t want = arg<uint64_t>(rq, 0);
      int32_t flavor = arg<int32_t>(rq, 8);
      uint32_t cnt = arg<uint32_t>(rq, 12);
      bool recurse = rq.id == gen::MIG_mach_vm_region_recurse;
      if (recurse && ((kind != Kobj::kTask && kind != Kobj::kTaskInfo) || rq.data_size < 16 || cnt < 12)) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      int target_task = resolve_task();
      bool self_task = (target_task == ipc::current_task() && target_task >= 0);
      const bool top = !recurse && flavor == 12;
      if (top && (rq.data_size < 16 || cnt < 5)) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      if ((!recurse && (kind != Kobj::kTask || !self_task || (!top && flavor != 9 && flavor != 10))) ||
          target_task < 0) {
        ILOG(kMissing, "mach_vm_region task %llu flavor %d", (unsigned long long)rq.kobj_data, flavor);
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      uint64_t lo = 0, hi = 0, off = 0;
      int prot = 0;
      bool shared = false;
      if (self_task) {
        memobj::Region region;
        if (!memobj::region(want, &region)) { n = r.simple(1); return 0; }
        lo = region.lo;
        hi = region.hi;
        off = region.offset;
        prot = region.prot;
        shared = region.shared;
      } else {
        int32_t target_pid = ipc::pid_of_task(target_task);
        if (proc::cred().euid != 0) {
          proc::Cred tc{};
          if (identity::ios() || target_pid <= 0 || !proc::cred_of_pid(target_pid, &tc) ||
              tc.euid != proc::cred().euid) {
            n = r.simple(KERN_INVALID_ARGUMENT);
            return 0;
          }
        }
        int hp = proc::host_pid_of(target_pid);
        if (hp <= 0) { n = r.simple(KERN_INVALID_ARGUMENT); return 0; }
        char maps_path[64];
        path::format_proc_pid(maps_path, sizeof maps_path, hp, "/maps");
        int fd = open(maps_path, O_RDONLY | O_CLOEXEC);
        if (fd >= 0) {
          memobj::Region region{};
          if (memobj::region_from_maps_fd(fd, want, &region)) {
            lo = region.lo;
            hi = region.hi;
            off = region.offset;
            prot = region.prot;
            shared = region.shared;
          }
          close(fd);
        }
        if (!hi) { n = r.simple(1); return 0; }
      }
      ReplySpec sp;
      if (recurse) {
        uint32_t info[16] = {};
        info[0] = prot;
        info[1] = 7;
        info[2] = 1;
        memcpy(info + 3, &off, 8);
        uint32_t words = cnt < 16 ? 12 : 16;
        if (words == 16 && self_task) info[6] = resident_pages(lo, hi, 64ull << 20);
        info[words - 5] = (shared ? 4u : 2u) << 24;
        sp.u64(lo);
        sp.u64(hi - lo);
        sp.u32(0);
        sp.u32(words);
        sp.append(info, words * 4);
        n = r.spec(sp);
        return 0;
      }
      sp.ports.push_back(0);
      sp.u64(lo);
      sp.u64(hi - lo);
      if (top) {
        uint32_t info[5] = {};
        info[shared ? 3 : 2] = resident_pages(lo, hi, UINT64_MAX);
        info[4] = shared ? 4 : 2;
        sp.u32(5);
        sp.append(info, sizeof info);
        n = r.spec(sp);
        return 0;
      }
      uint32_t words = flavor == 9 ? 9 : 8;
      if (cnt < words) words = cnt;
      uint8_t info[36] = {};
      int32_t v32[5] = {prot, 7, 1 , shared, 0};
      memcpy(info, v32, 20);
      if (flavor == 9) memcpy(info + 20, &off, 8);
      else { uint32_t o32 = static_cast<uint32_t>(off); memcpy(info + 20, &o32, 4); }
      sp.u32(words);
      sp.append(info, words * 4);
      n = r.spec(sp);
      return 0;
    }
    case gen::MIG_vm_copy:
    case gen::MIG_mach_vm_copy: {
      uint64_t src = arg<uint64_t>(rq, 0), size = arg<uint64_t>(rq, 8), dst = arg<uint64_t>(rq, 16);
      if (static_cast<int>(rq.kobj_data) != ipc::current_task() || !vm::range_in_guest(src, size) ||
          !vm::range_in_guest(dst, size)) {
        ILOG(kMissing, "mach_vm_copy task %llu %#llx+%#llx -> %#llx: not this task's memory",
             (unsigned long long)rq.kobj_data, (unsigned long long)src, (unsigned long long)size,
             (unsigned long long)dst);
        n = r.simple(1);
        return 0;
      }
      int kr = memobj::vm_copy(src, size, dst);
      n = r.simple(kr);
      return 0;
    }
    case gen::MIG_mach_port_destroy: {
      if ((rq.bits & MACH_MSGH_BITS_COMPLEX) || rq.data_size != 4) {
        n = r.simple(-304 );
        return 0;
      }
      if (kind != Kobj::kTask) {
        n = r.simple(16 );
        return 0;
      }
      n = r.simple(ipc::port_destroy(static_cast<int>(rq.kobj_data), arg<uint32_t>(rq, 0), rq.kobj_pid));
      return 0;
    }
    case gen::MIG_mach_port_get_refs: {
      if (kind != Kobj::kTask) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      uint32_t refs = 0;
      int kr = ipc::port_get_refs(static_cast<int>(rq.kobj_data), arg<uint32_t>(rq, 0),
                                  arg<uint32_t>(rq, 4), &refs);
      n = kr ? r.simple(kr) : r.simple(KERN_SUCCESS, &refs, sizeof refs);
      return 0;
    }
    case 3225:
    case gen::MIG_mach_port_kobject_from_user: {
      if (kind != Kobj::kTask || rq.data_size < 4 || static_cast<int>(rq.kobj_data) != ipc::current_task()) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      const uint32_t name = arg<uint32_t>(rq, 0);
      uint32_t ptype = 0;
      if (int kr = ipc::port_type(name, &ptype)) {
        n = r.simple(kr);
        return 0;
      }
      uint64_t kdata = 0;
      const Kobj ko = ipc::kobject_of(name, &kdata);
      uint32_t ikot = 0;
      switch (ko) {
        case Kobj::kThread: ikot = 1; break;
        case Kobj::kTask: ikot = 2; break;
        case Kobj::kHost: ikot = 3; break;
        case Kobj::kHostPriv: ikot = 4; break;
        case Kobj::kClock: ikot = 25; break;
        case Kobj::kSemaphore: ikot = 27; break;
        case Kobj::kIoMain:
        case Kobj::kIoObject:
        case Kobj::kIoIterator:
        case Kobj::kIoConnect: ikot = 29; break;
        case Kobj::kMemEntry: ikot = 32; break;
        case Kobj::kTaskName: ikot = 37; break;
        case Kobj::kVoucher: ikot = 39; break;
        case Kobj::kTaskIdentityToken: ikot = 50; break;
        case Kobj::kKcdata: ikot = 52; break;
        default: ikot = 0; break;
      }
      if (rq.id == 3225) {
        struct {
          uint32_t type;
          uint32_t addr;
        } out_v{ikot, 0};
        n = r.simple(KERN_SUCCESS, &out_v, sizeof out_v);
      } else {
        struct {
          uint32_t type;
          uint64_t addr;
        } __attribute__((packed)) out_v{ikot, 0};
        n = r.simple(KERN_SUCCESS, &out_v, sizeof out_v);
      }
      return 0;
    }
    case gen::MIG_task_map_kcdata_object_64: {
      if (kind != Kobj::kTask || static_cast<int>(rq.kobj_data) != ipc::current_task() || rq.nports != 1) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      uint64_t slot = 0;
      if (ipc::kobject_of(rq.ports[0], &slot) != Kobj::kKcdata) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      uint64_t addr = 0, size = 0;
      int kr = kcdata::map_into_self(slot, &addr, &size);
      if (kr) {
        n = r.simple(kr);
        return 0;
      }
      struct {
        uint64_t addr;
        uint64_t size;
      } out_v{addr, size};
      n = r.simple(KERN_SUCCESS, &out_v, sizeof out_v);
      return 0;
    }
    case gen::MIG_mach_port_extract_right: {
      uint32_t name = arg<uint32_t>(rq, 0), disp = arg<uint32_t>(rq, 4);
      if (kind != Kobj::kTask) { n = r.simple(16 ); return 0; }
      if (int kr = ipc::port_extract_right(static_cast<int>(rq.kobj_data), rq.kobj_pid, name, disp,
                                           &name, &disp)) {
        n = r.simple(kr);
        return 0;
      }
      n = r.ports(&name, &disp, 1);
      return 0;
    }
    case gen::MIG_mach_vm_read_overwrite:
    case gen::MIG_vm_read_overwrite: {
      if (kind != Kobj::kTask || rq.data_size < 24) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      uint64_t addr = arg<uint64_t>(rq, 0);
      uint64_t size = arg<uint64_t>(rq, 8);
      uint64_t dst = arg<uint64_t>(rq, 16);
      int32_t pid = ipc::pid_of_task(static_cast<int>(rq.kobj_data));
      int32_t hp = proc::host_pid_of(pid);
      if (hp <= 0 || (size > 0 && (!task_range_in_guest(pid, addr, size) || !vm::range_in_guest(dst, size)))) {
        n = r.simple(1);
        return 0;
      }
      if (size == 0) {
        uint64_t outsize = 0;
        n = r.simple(KERN_SUCCESS, &outsize, sizeof outsize);
        return 0;
      }
      if (size > (64u << 20)) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      static thread_local std::vector<uint8_t> stage;
      stage.resize(static_cast<size_t>(size));
      struct iovec l{stage.data(), static_cast<size_t>(size)};
      struct iovec rm{reinterpret_cast<void*>(addr), static_cast<size_t>(size)};
      ssize_t got = process_vm_readv(hp, &l, 1, &rm, 1, 0);
      if (got < 0 || static_cast<uint64_t>(got) != size || !trap::copy_out(dst, stage.data(), static_cast<size_t>(size))) {
        n = r.simple(1);
        return 0;
      }
      uint64_t outsize = size;
      n = r.simple(KERN_SUCCESS, &outsize, sizeof outsize);
      return 0;
    }
    case gen::MIG_mach_vm_read: {
      if (kind != Kobj::kTask || rq.data_size < 16) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      uint64_t addr = arg<uint64_t>(rq, 0), size = arg<uint64_t>(rq, 8);
      int32_t pid = ipc::pid_of_task(static_cast<int>(rq.kobj_data));
      int32_t hp = proc::host_pid_of(pid);
      if (hp <= 0 || !size || size > (64u << 20)) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      if (!task_range_in_guest(pid, addr, size)) {
        n = r.simple(1);
        return 0;
      }
      static thread_local std::vector<uint8_t> buf;
      buf.assign(size, 0);
      struct iovec l{buf.data(), size}, rm{reinterpret_cast<void*>(addr), size};
      if (process_vm_readv(hp, &l, 1, &rm, 1, 0) != static_cast<ssize_t>(size)) {
        n = r.simple(1);
        return 0;
      }
      ReplySpec sp;
      sp.has_ool = true;
      sp.ool = buf.data();
      sp.ool_len = static_cast<uint32_t>(size);
      uint32_t cnt = static_cast<uint32_t>(size);
      sp.payload.assign(reinterpret_cast<uint8_t*>(&cnt), reinterpret_cast<uint8_t*>(&cnt) + 4);
      n = r.spec(sp);
      return 0;
    }
    case gen::MIG_mach_port_peek: {
      if ((rq.bits & MACH_MSGH_BITS_COMPLEX) || rq.data_size != 16) {
        n = r.simple(-304 );
        return 0;
      }
      if (kind != Kobj::kTask) {
        n = r.simple(16 );
        return 0;
      }
      struct {
        uint32_t seqno, size;
        int32_t id;
        uint32_t cnt;
        uint8_t trailer[68];
      } out{};
      out.seqno = arg<uint32_t>(rq, 8);
      out.cnt = std::min<uint32_t>(arg<uint32_t>(rq, 12), sizeof out.trailer);
      int kr = ipc::port_peek(static_cast<int>(rq.kobj_data), rq.kobj_pid, arg<uint32_t>(rq, 0),
                              arg<uint32_t>(rq, 4), &out.seqno, &out.size, &out.id, out.trailer, &out.cnt);
      n = kr ? r.simple(kr) : r.simple(KERN_SUCCESS, &out, 16 + ((out.cnt + 3) & ~3u));
      return 0;
    }
    case gen::MIG_mach_port_get_context_from_user: {
      if ((rq.bits & MACH_MSGH_BITS_COMPLEX) || rq.data_size != 4) {
        n = r.simple(-304 );
        return 0;
      }
      if (kind != Kobj::kTask) {
        n = r.simple(16 );
        return 0;
      }
      if (static_cast<int>(rq.kobj_data) != ipc::current_task()) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      uint64_t ctx = 0;
      int kr = ipc::port_get_context(arg<uint32_t>(rq, 0), &ctx);
      n = kr ? r.simple(kr) : r.simple(KERN_SUCCESS, &ctx, 8);
      return 0;
    }
    case gen::MIG_mach_port_set_context: {
      if ((rq.bits & MACH_MSGH_BITS_COMPLEX) || rq.data_size != 12) {
        n = r.simple(-304 );
        return 0;
      }
      if (kind != Kobj::kTask) {
        n = r.simple(16 );
        return 0;
      }
      if (static_cast<int>(rq.kobj_data) != ipc::current_task()) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      n = r.simple(ipc::port_set_context(arg<uint32_t>(rq, 0), arg<uint64_t>(rq, 4)));
      return 0;
    }
    case gen::MIG_mach_port_set_attributes: {
      uint32_t cnt = rq.data_size >= 12 ? arg<uint32_t>(rq, 8) : 0;
      if ((rq.bits & MACH_MSGH_BITS_COMPLEX) || rq.data_size < 12 || cnt > 10 || rq.data_size != 12 + 4 * cnt) {
        n = r.simple(-304 );
        return 0;
      }
      if (kind != Kobj::kTask) {
        n = r.simple(16 );
        return 0;
      }
      int32_t info[10] = {};
      if (cnt) memcpy(info, rq.data + 12, 4 * cnt);
      n = r.simple(ipc::port_set_attributes_task(static_cast<int>(rq.kobj_data), rq.kobj_pid,
                                                 arg<uint32_t>(rq, 0), arg<int32_t>(rq, 4), info, cnt));
      return 0;
    }
    case gen::MIG_host_request_notification:
      if (rq.nports != 1 || rq.data_size < 4) n = r.simple(-304 );
      else if (kind != Kobj::kHost && kind != Kobj::kHostPriv) n = r.simple(KERN_INVALID_ARGUMENT);
      else n = r.simple(ipc::host_request_notification(arg<int32_t>(rq, 0), rq.ports[0], rq.port_disps[0]));
      return 0;
    case gen::MIG_clock_get_time: {
      struct timespec ts;
      clock_gettime(rq.kobj_data == 1 ? CLOCK_REALTIME : CLOCK_MONOTONIC, &ts);
      uint32_t v[2] = {static_cast<uint32_t>(ts.tv_sec), static_cast<uint32_t>(ts.tv_nsec)};
      n = r.simple(KERN_SUCCESS, v, 8);
      return 0;
    }
    case gen::MIG_thread_suspend:
      n = r.simple(kind == Kobj::kThread ? thread_suspend_port(rq.remote) : KERN_INVALID_ARGUMENT);
      return 0;
    case gen::MIG_thread_resume:
      n = r.simple(kind == Kobj::kThread ? thread_resume_port(rq.remote) : KERN_INVALID_ARGUMENT);
      return 0;
    case gen::MIG_thread_terminate: {
      n = r.simple(kind == Kobj::kThread ? thread_terminate_port(rq.remote) : KERN_INVALID_ARGUMENT);
      if ((rq.bits & 0x1f) == 17 ) ipc::port_deallocate(rq.remote);
      return 0;
    }
    case gen::MIG_thread_get_state_to_user: {
      if (kind != Kobj::kThread) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      uint32_t flavor = arg<uint32_t>(rq, 0), count = arg<uint32_t>(rq, 4);
      uint32_t reply[1 + 132] = {};
      if (count > 132) count = 132;
      int kr = thread_get_state_port(rq.remote, flavor, reply + 1, &count);
      reply[0] = count;
      n = kr ? r.simple(kr) : r.simple(KERN_SUCCESS, reply, 4 * (1 + count));
      return 0;
    }
    case gen::MIG_thread_info: {
      if (kind != Kobj::kThread || rq.data_size < 8) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      int32_t flavor = arg<int32_t>(rq, 0);
      if (flavor == 10 && ((rq.bits & MACH_MSGH_BITS_COMPLEX) || rq.data_size != 8 ||
                           !ipc::kobject_key(rq.remote, kind))) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      uint32_t count = arg<uint32_t>(rq, 4);
      if (count > 32) count = 32;
      uint32_t reply[1 + 32] = {};
      int kr = thread_info_port(rq.remote, flavor, reply + 1, &count);
      reply[0] = count;
      n = kr ? r.simple(kr) : r.simple(KERN_SUCCESS, reply, 4 * (1 + count));
      return 0;
    }
    case gen::MIG_thread_get_mach_voucher: {
      if ((rq.bits & MACH_MSGH_BITS_COMPLEX) || rq.size != 36 || rq.data_size != 4) {
        n = r.simple(-304 );
        return 0;
      }
      if (kind != Kobj::kThread) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      uint32_t name = 0;
      int kr = ipc::thread_get_voucher(rq.remote, &name);
      if (kr) {
        n = r.simple(kr);
        return 0;
      }
      uint32_t disp = MACH_MSG_TYPE_MOVE_SEND;
      n = r.ports(&name, &disp, 1);
      return 0;
    }
    case gen::MIG_thread_set_mach_voucher: {
      uint32_t dcnt = 0;
      if (rq.size >= 28) memcpy(&dcnt, rq.body, 4);
      if (!(rq.bits & MACH_MSGH_BITS_COMPLEX) || rq.size != 40 || dcnt != 1 || rq.nports != 1 ||
          rq.data_size != 0) {
        n = r.simple(-304 );
        return 0;
      }
      if (kind != Kobj::kThread) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      struct SetCtx {
        ThreadHost* caller;
        uint32_t voucher;
        uint8_t disp;
        int kr;
        bool ran;
      } sctx{c.th ? c.th : self_thread(), rq.ports[0], rq.port_disps[0], KERN_INVALID_ARGUMENT, false};
      thread_with_port_key(
          rq.remote,
          [](ThreadHost* th, uint64_t key, void* ctx) {
            auto* s = static_cast<SetCtx*>(ctx);
            if (th == s->caller) {
              s->kr = ipc::thread_set_voucher(key, s->voucher, s->disp, true);
              s->ran = true;
              return;
            }
            while (__atomic_exchange_n(&th->startup_lock, 1, __ATOMIC_ACQUIRE) != 0) sched_yield();
            const bool eligible = __atomic_load_n(&th->unstarted, __ATOMIC_ACQUIRE) != 0;
            s->kr = ipc::thread_set_voucher(key, s->voucher, s->disp, eligible);
            __atomic_store_n(&th->startup_lock, 0, __ATOMIC_RELEASE);
            s->ran = true;
          },
          &sctx);
      if (!sctx.ran) sctx.kr = ipc::thread_set_voucher(0, rq.ports[0], rq.port_disps[0], false);
      n = r.simple(sctx.kr);
      return 0;
    }
    case gen::MIG_thread_swap_mach_voucher: {
      uint32_t dcnt = 0;
      if (rq.size >= 28) memcpy(&dcnt, rq.body, 4);
      if (!(rq.bits & MACH_MSGH_BITS_COMPLEX) || rq.size != 52 || dcnt != 2 || rq.nports != 2 ||
          rq.data_size != 0) {
        n = r.simple(-304 );
        return 0;
      }
      n = r.simple(kind == Kobj::kThread ? KERN_NOT_SUPPORTED : KERN_INVALID_ARGUMENT);
      return 0;
    }
    case gen::MIG_thread_policy: {
      if (kind != Kobj::kThread || (rq.bits & MACH_MSGH_BITS_COMPLEX) || rq.data_size < 12) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      const int32_t policy = arg<int32_t>(rq, 0);
      const uint32_t count = arg<uint32_t>(rq, 4);
      if (count > qos_nice::kPolicyBaseMax || rq.data_size < 12 + 4 * count) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      int32_t base[qos_nice::kPolicyBaseMax] = {};
      if (count) memcpy(base, rq.data + 8, 4 * count);
      const auto act = qos_nice::decode_thread_policy(policy, count, base);
      if (act.kr == KERN_SUCCESS && act.op != qos_nice::PolicyOp::kNoop)
        threads::qos_nice_apply_policy(rq.remote, act);
      n = r.simple(act.kr);
      return 0;
    }
    case gen::MIG_thread_set_policy: {
      uint32_t dcnt = 0;
      if (rq.size >= 28) memcpy(&dcnt, rq.body, 4);
      if (kind != Kobj::kThread || !(rq.bits & MACH_MSGH_BITS_COMPLEX) || dcnt != 1 ||
          rq.nports != 1 || !rq.ports[0] || rq.data_size < 12) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      const int32_t policy = arg<int32_t>(rq, 0);
      const uint32_t base_count = arg<uint32_t>(rq, 4);
      if (base_count > qos_nice::kPolicyBaseMax || rq.data_size < 12 + 4 * base_count) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      const uint32_t limit_off = 8 + 4 * base_count;
      const uint32_t limit_count = arg<uint32_t>(rq, limit_off);
      if (limit_count > qos_nice::kPolicyLimitMax ||
          rq.data_size < limit_off + 4 + 4 * limit_count) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      int32_t base[qos_nice::kPolicyBaseMax] = {};
      int32_t limit[qos_nice::kPolicyLimitMax] = {};
      if (base_count) memcpy(base, rq.data + 8, 4 * base_count);
      if (limit_count) memcpy(limit, rq.data + limit_off + 4, 4 * limit_count);
      const auto act = qos_nice::decode_thread_set_policy(policy, base_count, base, limit_count, limit);
      if (act.kr == KERN_SUCCESS && act.op != qos_nice::PolicyOp::kNoop)
        threads::qos_nice_apply_policy(rq.remote, act);
      n = r.simple(act.kr);
      return 0;
    }
    case gen::MIG_thread_policy_set: {
      if (kind != Kobj::kThread || (rq.bits & MACH_MSGH_BITS_COMPLEX) || rq.data_size < 8) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      const uint32_t flavor = arg<uint32_t>(rq, 0), count = arg<uint32_t>(rq, 4);
      if (count > qos_nice::kThreadPolicyStateMax || rq.data_size < 8 + 4 * count) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      int32_t words[qos_nice::kThreadPolicyStateMax] = {};
      if (count) memcpy(words, rq.data + 8, 4 * count);
      const auto act = qos_nice::decode_thread_policy_set(flavor, count, words);
      if (act.kr == KERN_SUCCESS && act.op != qos_nice::PolicyOp::kNoop)
        threads::qos_nice_apply_policy(rq.remote, act);
      n = r.simple(act.kr);
      return 0;
    }
    case gen::MIG_thread_policy_get: {
      uint32_t flavor = arg<uint32_t>(rq, 0), want = arg<uint32_t>(rq, 4), get_default = arg<uint32_t>(rq, 8);
      uint32_t info[5] = {};
      uint32_t cnt;
      switch (flavor) {
        case 1: cnt = 1; info[0] = 1; break;
        case 2: case 10:
          cnt = flavor == 2 ? 4 : 5;
          get_default = 1;
          info[1] = 120000;
          info[2] = 240000;
          info[3] = 1;
          info[4] = 97;
          break;
        case 3: case 4: case 5: case 7: case 8: cnt = 1; break;
        case 9: cnt = 2; break;
        default: cnt = 0; break;
      }
      if (!cnt || (want < cnt && flavor != 1)) {
        n = r.simple(4 );
        return 0;
      }
      if (want < cnt) cnt = want;
      uint32_t reply[7] = {cnt};
      memcpy(reply + 1, info, 4 * cnt);
      reply[1 + cnt] = get_default;
      n = r.simple(KERN_SUCCESS, reply, 4 * (cnt + 2));
      return 0;
    }
    case gen::MIG_task_policy_get: {
      if ((rq.bits & MACH_MSGH_BITS_COMPLEX) || rq.data_size != 12) {
        n = r.simple(-304 );
        return 0;
      }
      uint32_t flavor = arg<uint32_t>(rq, 0), want = arg<uint32_t>(rq, 4), get_default = arg<uint32_t>(rq, 8);
      int32_t role = 0;
      if ((kind != Kobj::kTask && kind != Kobj::kTaskName) ||
          !proc::task_role_of_pid(rq.kobj_pid, &role)) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      uint32_t cnt = 0;
      uint32_t info[16] = {};
      switch (flavor) {
        case 1: cnt = 1; info[0] = get_default ? 0 : static_cast<uint32_t>(role); break;
        case 3: {
          cnt = 16;
          if (!get_default) {
            proc::TaskSuppressionPolicy sup{};
            if (!proc::task_suppression_of_pid(rq.kobj_pid, &sup)) {
              n = r.simple(KERN_INVALID_ARGUMENT);
              return 0;
            }
            info[0] = sup.active ? 1u : 0u;
            info[1] = sup.lowpri_cpu ? 1u : 0u;
            info[2] = static_cast<uint32_t>(sup.timer_throttle);
            info[3] = sup.disk_throttle ? 1u : 0u;
            info[6] = static_cast<uint32_t>(sup.throughput_qos);
            info[7] = sup.suppressed_cpu ? 1u : 0u;
            info[8] = sup.background_sockets ? 1u : 0u;
          }
          break;
        }
        case 8: case 9: cnt = 2; break;
        default: cnt = 0; break;
      }
      if (!cnt || want < cnt) {
        n = r.simple(KERN_INVALID_ARGUMENT);
        return 0;
      }
      uint32_t reply[18] = {};
      reply[0] = cnt;
      memcpy(reply + 1, info, 4 * cnt);
      reply[1 + cnt] = get_default;
      n = r.simple(KERN_SUCCESS, reply, 4 * (cnt + 2));
      return 0;
    }
    case gen::MIG_task_policy_set: {
      uint32_t cnt = rq.data_size >= 8 ? arg<uint32_t>(rq, 4) : 0;
      if ((rq.bits & MACH_MSGH_BITS_COMPLEX) || rq.data_size < 8 || cnt > 16 || rq.data_size != 8 + 4 * cnt) {
        n = r.simple(-304 );
        return 0;
      }
      const uint32_t flavor = arg<uint32_t>(rq, 0);
      if (flavor == 1 && cnt >= 1 && kind == Kobj::kTask) {
        int32_t role = arg<int32_t>(rq, 8);
        if ((!identity::mac() && rq.kobj_pid == proc::self_pid()) || role < 1 || role > 7) {
          n = r.simple(KERN_INVALID_ARGUMENT);
          return 0;
        }
        if (role == 1 || role == 2 || role == 7)
          proc::set_task_role_of_pid(rq.kobj_pid, role);
      } else if (flavor == 3) {
        if (!identity::mac() || kind != Kobj::kTask || cnt < 16) {
          n = r.simple(KERN_INVALID_ARGUMENT);
          return 0;
        }
        auto valid_latency_qos = [](int32_t t) {
          return t == 0 || (static_cast<uint32_t>(t) >= 0x00FF0001u &&
                            static_cast<uint32_t>(t) <= 0x00FF0006u);
        };
        auto valid_throughput_qos = [](int32_t t) {
          return t == 0 || (static_cast<uint32_t>(t) >= 0x00FE0001u &&
                            static_cast<uint32_t>(t) <= 0x00FE0006u);
        };
        const int32_t timer_throttle = arg<int32_t>(rq, 8 + 2 * 4);
        const int32_t throughput_qos = arg<int32_t>(rq, 8 + 6 * 4);
        if (!valid_latency_qos(timer_throttle) || !valid_throughput_qos(throughput_qos)) {
          n = r.simple(KERN_INVALID_ARGUMENT);
          return 0;
        }
        proc::TaskSuppressionPolicy sup{};
        sup.active = arg<int32_t>(rq, 8 + 0 * 4) ? 1 : 0;
        sup.lowpri_cpu = arg<int32_t>(rq, 8 + 1 * 4) ? 1 : 0;
        sup.timer_throttle = timer_throttle;
        sup.disk_throttle = arg<int32_t>(rq, 8 + 3 * 4) ? 1 : 0;
        sup.throughput_qos = throughput_qos;
        sup.suppressed_cpu = arg<int32_t>(rq, 8 + 7 * 4) ? 1 : 0;
        sup.background_sockets = arg<int32_t>(rq, 8 + 8 * 4) ? 1 : 0;
        if (!proc::set_task_suppression_of_pid(rq.kobj_pid, sup)) {
          n = r.simple(KERN_INVALID_ARGUMENT);
          return 0;
        }
      }
      n = r.simple(KERN_SUCCESS);
      return 0;
    }
    default:
      break;
  }
  switch (rq.id) {
    case gen::MIG_mach_port_assert_attributes:
    case gen::MIG_thread_wire:
    case gen::MIG_thread_depress_abort_from_user:
      n = r.simple(KERN_SUCCESS);
      return 0;
    default:
      break;
  }
  ILOG(kMissing, "MIG %u %s on kobject %d", rq.id, routine_name(rq.id), static_cast<int>(kind));
  n = r.simple(MIG_BAD_ID);
  (void)c;
  (void)KERN_NOT_SUPPORTED;
  return 0;
}

void before_fork() { g_cpuidle_mu.lock(); }

void after_fork(bool child) {
  if (child) {
    g_cpuidle_track.clear();
    reset_task_mem_cache();
  }
  g_cpuidle_mu.unlock();
}

}
