// SPDX-License-Identifier: GPL-3.0-or-later

#include "memobj.h"

#include "gpu.h"

#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/sendfile.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <vector>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <vector>

#include "entry_maps.h"
#include "fileport.h"
#include "ipc.h"
#include "isa_compat.h"
#include "loader.h"
#include "lock.h"
#include "log.h"
#include "maps_reader.h"
#include "open_guard.h"
#include "path.h"
#include "proc.h"
#include "region_notes.h"
#include "shm.h"
#include "signals.h"
#include "vm.h"

namespace idroid::memobj {
namespace {

struct Entry {
  bool used;
  bool immutable;
  bool reserved;
  int32_t owner;
  int32_t backing;
  uint64_t base;
  uint64_t size;
  std::atomic<uint64_t> file_size;
  std::atomic<uint64_t> ref_state;
  Ledger ledger;
  uint32_t gen;
};

constexpr int kEntries = 4096;
constexpr int32_t kCollectMin = 1024;
constexpr int32_t kDeadCollectStep = 64;
constexpr int64_t kDeadBytesCollectStep = 32ll << 20;
constexpr uint64_t kSizeSeqStep = uint64_t{1} << 32;
constexpr int kRemoteMaps = 512;
constexpr uint64_t kRemoteLo = 0x410000000ull;
constexpr uint64_t kRemoteHi = 0x4f0000000ull;
constexpr uint64_t kCowMinSize = 64 * 1024;
constexpr uint64_t kHostPage = 4096;

constexpr int kKernInvalidAddress = 1;
constexpr int kKernProtectionFailure = 2;
constexpr int kKernResourceShortage = 6;
constexpr int kKernNoAccess = 8;

struct RemoteMap {
  std::atomic<uint32_t> state;
  std::atomic<int32_t> target_task;
  int32_t entry_id;
  int32_t prot;
  std::atomic<uint64_t> addr;
  std::atomic<uint64_t> end;
  uint64_t offset;
  bool immutable;
};

struct Table {
  shm::Lock lock;
  std::atomic<int32_t> used;
  std::atomic<int32_t> collect_at;
  std::atomic<int32_t> dead_entries;
  std::atomic<int32_t> dead_collect_at;
  int32_t collect_owner_pid;
  std::atomic<int64_t> dead_bytes;
  std::atomic<int64_t> dead_bytes_collect_at;
  int64_t collect_started_ns;
  uint64_t collect_token;
  std::atomic<uint32_t> collector_wake;
  std::atomic<uint32_t> collector_sleeping;
  std::atomic<uint32_t> collector_stop;
  std::atomic<int32_t> collector_pid;
  uint64_t remote_cursor;
  int32_t remote_hint;
  Entry entries[kEntries];
  RemoteMap remote[kRemoteMaps];
};

Table* g;
pthread_t g_collector_thread{};
pid_t g_collector_owner_pid = 0;

struct LocalMap {
  uint64_t lo, hi;
  int entry_id;
  uint64_t file_off;
  int orig_prot;
  bool cow_ro;
  bool shared;
  bool immutable;
};

RegionNotes g_regions;
RegionNotes g_fresh;

constexpr int kLocalMaps = 512;
LocalMap g_local[kLocalMaps];
int g_local_used = 0;
Lock g_local_lock;
std::atomic<uint32_t> g_local_count{0};
std::atomic<uint32_t> g_cow_count{0};

struct LocalGuard {
  Hold h{g_local_lock};
};

struct CompletedMapping {
  uint64_t lo, hi;
  uint64_t gen;
  int access;
};

constexpr int kCompletedMapping = 64;
CompletedMapping g_completed[kCompletedMapping];
uint32_t g_completed_next = 0;
uint64_t g_completed_gen = 0;
Lock g_completed_lock;
std::atomic<uint32_t> g_completed_count{0};

struct CompletedGuard {
  Hold h{g_completed_lock};
};

void record_completed_mapping(uint64_t lo, uint64_t hi, int access) {
  CompletedGuard cg;
  uint64_t gen = ++g_completed_gen;
  CompletedMapping& slot = g_completed[g_completed_next++ % kCompletedMapping];
  if (slot.gen == 0) g_completed_count.fetch_add(1, std::memory_order_relaxed);
  slot = {lo, hi, gen, access};
}

void invalidate_completed_mapping(uint64_t u0, uint64_t u1, int prot = PROT_NONE) {
  if (g_completed_count.load(std::memory_order_relaxed) == 0) return;
  CompletedGuard cg;
  for (int i = 0; i < kCompletedMapping; ++i) {
    CompletedMapping& s = g_completed[i];
    if (s.gen == 0 || (s.access & prot) || s.hi <= u0 || s.lo >= u1) continue;
    if (u0 <= s.lo && u1 >= s.hi) {
      s = {};
      g_completed_count.fetch_sub(1, std::memory_order_relaxed);
    } else if (u0 <= s.lo) {
      s.lo = u1;
    } else if (u1 >= s.hi) {
      s.hi = u0;
    } else {
      uint64_t right_hi = s.hi;
      uint64_t gen = s.gen;
      s.hi = u0;
      int idx = static_cast<int>(g_completed_next++ % kCompletedMapping);
      if (idx == i) idx = static_cast<int>(g_completed_next++ % kCompletedMapping);
      CompletedMapping& right = g_completed[idx];
      if (right.gen == 0) g_completed_count.fetch_add(1, std::memory_order_relaxed);
      right = {u1, right_hi, gen, s.access};
    }
  }
}

bool retry_completed_mapping(uint64_t fault_addr, int access) {
  if (g_completed_count.load(std::memory_order_relaxed) == 0) return false;
  uint64_t best_gen = 0;
  {
    CompletedGuard cg;
    for (int i = 0; i < kCompletedMapping; ++i) {
      const CompletedMapping& s = g_completed[i];
      if (s.access == access && s.gen > best_gen && fault_addr >= s.lo && fault_addr < s.hi) best_gen = s.gen;
    }
  }
  if (best_gen == 0) return false;
  static thread_local uint64_t tls_retry_page = 0;
  static thread_local uint64_t tls_retry_gen = 0;
  uint64_t page = fault_addr & ~(vm::kPage - 1);
  if (tls_retry_page == page && tls_retry_gen == best_gen) return false;
  tls_retry_page = page;
  tls_retry_gen = best_gen;
  return true;
}

bool wait_remote_slot(const RemoteMap& rm) {
  struct timespec ts {
    0, 100000
  };
  for (int spin = 0; spin < 2000; ++spin) {
    if (rm.state.load(std::memory_order_acquire) != 2) return true;
    nanosleep(&ts, nullptr);
  }
  return rm.state.load(std::memory_order_acquire) != 2;
}

inline void erase_slot_locked(int i) {
  if (i < 0 || i >= g_local_used) return;
  if (g_local[i].cow_ro) g_cow_count.fetch_sub(1, std::memory_order_relaxed);
  --g_local_used;
  if (i < g_local_used) g_local[i] = g_local[g_local_used];
  g_local[g_local_used] = {};
  g_local_count.store(static_cast<uint32_t>(g_local_used), std::memory_order_relaxed);
}

bool insert_slot_locked(const LocalMap& m) {
  if (g_local_used >= kLocalMaps) {
    int victim = -1;
    for (int i = 0; i < g_local_used; ++i) {
      if (!g_local[i].cow_ro) {
        victim = i;
        break;
      }
    }
    if (victim < 0) return false;
    erase_slot_locked(victim);
  }
  g_local[g_local_used++] = m;
  g_local_count.store(static_cast<uint32_t>(g_local_used), std::memory_order_relaxed);
  if (m.cow_ro) g_cow_count.fetch_add(1, std::memory_order_relaxed);
  return true;
}

void remove_overlap_locked(uint64_t lo, uint64_t hi) {
  g_regions.forget(lo, hi);
  g_fresh.forget(lo, hi);
  if (hi <= lo || g_local_used == 0) return;
  for (int i = g_local_used - 1; i >= 0; --i) {
    if (i >= g_local_used) continue;
    LocalMap& m = g_local[i];
    if (m.hi <= lo || m.lo >= hi) continue;
    if (lo <= m.lo && hi >= m.hi) {
      erase_slot_locked(i);
    } else if (lo <= m.lo) {
      uint64_t delta = hi - m.lo;
      m.lo = hi;
      m.file_off += delta;
    } else if (hi >= m.hi) {
      m.hi = lo;
    } else {
      LocalMap right = m;
      right.lo = hi;
      right.file_off += (hi - m.lo);
      m.hi = lo;
      if (!insert_slot_locked(right) && right.cow_ro && (right.orig_prot & PROT_WRITE)) {
        mprotect(reinterpret_cast<void*>(right.lo), right.hi - right.lo, right.orig_prot);
        bump_maps_gen();
      }
    }
  }
}

void ensure_table() {
  static bool done = false;
  if (done) return;
  done = true;
  if (!g) {
    g = shm::make<Table>();
    g->collect_at.store(kCollectMin, std::memory_order_relaxed);
    g->dead_collect_at.store(kDeadCollectStep, std::memory_order_relaxed);
    g->dead_bytes_collect_at.store(kDeadBytesCollectStep, std::memory_order_relaxed);
  }
}

void file_of(int i, char* out, size_t cap) {
  path::format_shm_mem(out, cap, path::shm_dir(), i);
}

inline uint32_t entry_ports(uint64_t ref_state) {
  return static_cast<uint32_t>(ref_state);
}

inline uint32_t entry_ports_acquire(const Entry& e) {
  return entry_ports(e.ref_state.load(std::memory_order_acquire));
}

struct EntrySnapshot {
  bool used;
  bool immutable;
  int32_t backing;
  uint64_t base;
  uint64_t size;
};

EntrySnapshot snapshot_entry_locked(int i) {
  const Entry& e = g->entries[i];
  return {e.used, e.immutable, e.backing, e.base, e.size};
}

int fd_for(int i, bool rdonly = false) {
  EntrySnapshot e{};
  {
    shm::Hold h(g->lock);
    e = snapshot_entry_locked(i);
  }
  if (!e.used) return -1;
  int file_id = e.backing > 0 ? e.backing : i;
  char p[path::kMax + 64];
  file_of(file_id, p, sizeof p);
  int fd = open(p, (rdonly ? O_RDONLY : O_RDWR) | O_CLOEXEC);
  if (fd < 0) logf("ikernel: memory entry %d: open %s: %s", file_id, p, strerror(errno));
  return fd;
}

void add_ref_locked(int i) {
  Entry& e = g->entries[i];
  const uint64_t prev = e.ref_state.fetch_add(1, std::memory_order_acq_rel);
  if (entry_ports(prev) == 0) {
    if (e.backing == 0) {
      const int64_t fsize = static_cast<int64_t>(e.file_size.load(std::memory_order_relaxed));
      g->dead_bytes.fetch_sub(fsize, std::memory_order_acq_rel);
    }
    g->dead_entries.fetch_sub(1, std::memory_order_acq_rel);
  }
  ++e.gen;
}

void drop_ref(int i) {
  if (!g || i <= 0 || i >= kEntries) return;
  Entry& e = g->entries[i];
  const bool owns_file = e.backing == 0;
  uint64_t state = e.ref_state.load(std::memory_order_acquire);
  for (;;) {
    const uint32_t ports = entry_ports(state);
    if (ports == 0) return;
    if (ports > 1) {
      if (e.ref_state.compare_exchange_weak(state, state - 1, std::memory_order_acq_rel,
                                            std::memory_order_acquire)) {
        return;
      }
      continue;
    }
    const int64_t fsize = owns_file ? static_cast<int64_t>(e.file_size.load(std::memory_order_acquire)) : 0;
    g->dead_entries.fetch_add(1, std::memory_order_acq_rel);
    if (owns_file) g->dead_bytes.fetch_add(fsize, std::memory_order_acq_rel);
    if (e.ref_state.compare_exchange_strong(state, state - 1, std::memory_order_acq_rel,
                                            std::memory_order_acquire)) {
      return;
    }
    if (owns_file) g->dead_bytes.fetch_sub(fsize, std::memory_order_acq_rel);
    g->dead_entries.fetch_sub(1, std::memory_order_acq_rel);
  }
}

bool grow_backing_file(int fd, int file_id, uint64_t need_size) {
  if (file_id <= 0 || file_id >= kEntries || need_size > static_cast<uint64_t>(INT64_MAX)) return false;
  shm::Hold h(g->lock);
  Entry& e = g->entries[file_id];
  if (!e.used || e.backing != 0) return false;
  const uint64_t cur = e.file_size.load(std::memory_order_relaxed);
  if (need_size <= cur) return true;
  struct stat st {};
  if (fstat(fd, &st) != 0 || st.st_size < 0) return false;
  uint64_t actual = static_cast<uint64_t>(st.st_size);
  if (actual < need_size) {
    int rc;
    do {
      rc = e.reserved
          ? fallocate(fd, 0, static_cast<off_t>(actual), static_cast<off_t>(need_size - actual))
          : ftruncate(fd, static_cast<off_t>(need_size));
    } while (rc != 0 && errno == EINTR);
    if (rc != 0) return false;
    actual = need_size;
  }
  if (actual > cur) {
    e.file_size.store(actual, std::memory_order_release);
    e.ref_state.fetch_add(kSizeSeqStep, std::memory_order_acq_rel);
  }
  return true;
}

void free_entry(int i) {
  Entry& e = g->entries[i];
  const int32_t b = e.backing;
  const int64_t fsize = static_cast<int64_t>(e.file_size.load(std::memory_order_relaxed));
  if (entry_ports_acquire(e) == 0) {
    if (b == 0) g->dead_bytes.fetch_sub(fsize, std::memory_order_acq_rel);
    g->dead_entries.fetch_sub(1, std::memory_order_acq_rel);
  }
  if (b > 0 && b < kEntries) {
    drop_ref(b);
  } else {
    char p[path::kMax + 64];
    file_of(i, p, sizeof p);
    unlink(p);
  }
  e.used = false;
  e.backing = 0;
  e.base = 0;
  e.file_size.store(0, std::memory_order_relaxed);
  e.ref_state.store(0, std::memory_order_relaxed);
  ++e.gen;
  g->used.fetch_sub(1, std::memory_order_relaxed);
}

void discard_new_entry(int idx) {
  shm::Hold h(g->lock);
  free_entry(idx);
}

void init_thresholds_locked() {
  if (g->collect_at.load(std::memory_order_relaxed) == 0)
    g->collect_at.store(kCollectMin, std::memory_order_relaxed);
  if (g->dead_collect_at.load(std::memory_order_relaxed) == 0)
    g->dead_collect_at.store(kDeadCollectStep, std::memory_order_relaxed);
  if (g->dead_bytes_collect_at.load(std::memory_order_relaxed) == 0)
    g->dead_bytes_collect_at.store(kDeadBytesCollectStep, std::memory_order_relaxed);
}

bool threshold_reached_unlocked() {
  const int32_t collect_at = g->collect_at.load(std::memory_order_relaxed);
  const int32_t dead_at = g->dead_collect_at.load(std::memory_order_relaxed);
  const int64_t dead_bytes_at = g->dead_bytes_collect_at.load(std::memory_order_relaxed);
  return (collect_at > 0 && g->used.load(std::memory_order_relaxed) >= collect_at) ||
         (dead_at > 0 && g->dead_entries.load(std::memory_order_relaxed) >= dead_at) ||
         (dead_bytes_at > 0 && g->dead_bytes.load(std::memory_order_relaxed) >= dead_bytes_at);
}

bool threshold_reached_locked() {
  init_thresholds_locked();
  return threshold_reached_unlocked();
}

void finish_collect_locked(uint64_t claim_token, bool complete, const bool* examined,
                           const uint32_t* cand_gen, int* used_out) {
  int32_t baseline_dead = 0;
  int64_t baseline_dead_bytes = 0;
  if (!complete || examined) {
    for (int i = 1; i < kEntries; ++i) {
      const Entry& e = g->entries[i];
      if (!e.used || entry_ports_acquire(e) != 0) continue;
      if (complete && (!examined[i] || e.backing != 0 || e.gen != cand_gen[i])) continue;
      ++baseline_dead;
      if (e.backing == 0) {
        baseline_dead_bytes += static_cast<int64_t>(e.file_size.load(std::memory_order_relaxed));
      }
    }
  }
  const int32_t used = g->used.load(std::memory_order_relaxed);
  int32_t next_collect = used * 2 < kCollectMin ? kCollectMin : used * 2;
  if (next_collect > kEntries - 64) next_collect = kEntries - 64;
  g->collect_at.store(next_collect, std::memory_order_relaxed);
  g->dead_collect_at.store(baseline_dead + kDeadCollectStep, std::memory_order_relaxed);
  g->dead_bytes_collect_at.store(baseline_dead_bytes + kDeadBytesCollectStep,
                                 std::memory_order_relaxed);
  if (claim_token != 0 && g->collect_token == claim_token) g->collect_owner_pid = 0;
  *used_out = used;
}

bool scan_mapped_entries(bool (&cand)[kEntries], size_t remaining, bool track_fd = false) {
  int32_t pids[1024];
  int n = proc::host_pids(pids, 1024);
  bool complete = true;
  for (int k = 0; k < n && complete && remaining; ++k) {
    char p[64];
    path::format_proc_pid(p, sizeof p, pids[k], "/maps");
    int fd;
    if (track_fd) {
      Hold open_guard(trap::g_open_lock);
      int raw = open(p, O_RDONLY | O_CLOEXEC);
      if (raw >= 0) {
        int hi = fcntl(raw, F_DUPFD_CLOEXEC, fileport::kPrivate);
        if (hi >= 0) {
          close(raw);
          fd = hi;
        } else {
          fd = raw;
        }
        trap::g_collector_fd = fd;
      } else {
        fd = -1;
      }
    } else {
      fd = open(p, O_RDONLY | O_CLOEXEC);
    }
    if (fd < 0) {
      if (errno != ENOENT && errno != ESRCH) complete = false;
      continue;
    }
    complete = exclude_mapped_entries(cand, remaining, [fd](char* buf, size_t n) { return read(fd, buf, n); });
    if (track_fd) {
      Hold open_guard(trap::g_open_lock);
      close(fd);
      trap::g_collector_fd = -1;
    } else {
      close(fd);
    }
  }
  return complete;
}

void collect_unlocked(uint64_t claim_token = 0, bool track_fd = false) {
  bool cand[kEntries] = {};
  bool examined[kEntries] = {};
  uint32_t cand_gen[kEntries] = {};
  int freed = 0;
  int used = 0;
  size_t remaining = 0;
  {
    shm::Hold h(g->lock);
    for (int i = 1; i < kEntries; ++i) {
      if (g->entries[i].used && g->entries[i].backing > 0 &&
          entry_ports_acquire(g->entries[i]) == 0) {
        free_entry(i);
        ++freed;
      }
    }
    for (int i = 1; i < kEntries; ++i) {
      if (g->entries[i].used && g->entries[i].backing == 0 &&
          entry_ports_acquire(g->entries[i]) == 0) {
        cand[i] = true;
        examined[i] = true;
        cand_gen[i] = g->entries[i].gen;
        ++remaining;
      }
    }
    if (remaining == 0) finish_collect_locked(claim_token, true, nullptr, nullptr, &used);
  }
  if (remaining == 0) {
    ILOG(kVm, "memory entries: %d freed, %d in use", freed, used);
    return;
  }
  const bool complete = scan_mapped_entries(cand, remaining, track_fd);
  {
    shm::Hold h(g->lock);
    if (complete) {
      for (int i = 1; i < kEntries; ++i)
        if (cand[i] && g->entries[i].used && g->entries[i].gen == cand_gen[i] &&
            g->entries[i].backing == 0 && entry_ports_acquire(g->entries[i]) == 0) {
          free_entry(i);
          ++freed;
        }
    }
    finish_collect_locked(claim_token, complete, examined, cand_gen, &used);
  }
  ILOG(kVm, "memory entries: %d freed, %d in use%s", freed, used, complete ? "" : " (a process could not be read)");
}

uint64_t claim_threshold_collect() {
  struct timespec ts {};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  const int64_t now_ns = static_cast<int64_t>(ts.tv_sec) * 1000000000LL + ts.tv_nsec;
  const int32_t self = static_cast<int32_t>(getpid());
  shm::Hold h(g->lock);
  if (!threshold_reached_locked()) return 0;
  const int32_t owner = g->collect_owner_pid;
  if (owner != 0 &&
      (kill(owner, 0) == 0 || errno == EPERM) &&
      now_ns - g->collect_started_ns < 500000000LL) {
    return 0;
  }
  g->collect_owner_pid = self;
  g->collect_started_ns = now_ns;
  if (++g->collect_token == 0) ++g->collect_token;
  return g->collect_token;
}

void reclaim_dead_remote();

bool request_async_collect() {
  const int32_t cpid = g->collector_pid.load(std::memory_order_acquire);
  if (cpid <= 0) return false;
  if (kill(cpid, 0) != 0 && errno != EPERM) {
    int32_t exp = cpid;
    g->collector_pid.compare_exchange_strong(exp, 0, std::memory_order_acq_rel);
    return false;
  }
  g->collector_wake.fetch_add(1, std::memory_order_seq_cst);
  if (g->collector_sleeping.load(std::memory_order_seq_cst) != 0)
    shm::futex_wake_one(&g->collector_wake);
  return true;
}

void* collector_main(void*) {
  prctl(PR_SET_NAME, "ik-memobj-gc", 0, 0, 0);
  setpriority(PRIO_PROCESS, 0, 10);
  uint32_t seen = 0;
  for (;;) {
    if (g->collector_stop.load(std::memory_order_acquire) != 0) return nullptr;
    uint32_t cur = g->collector_wake.load(std::memory_order_acquire);
    if (cur == seen) {
      g->collector_sleeping.store(1, std::memory_order_seq_cst);
      if (g->collector_stop.load(std::memory_order_seq_cst) != 0) {
        g->collector_sleeping.store(0, std::memory_order_relaxed);
        return nullptr;
      }
      cur = g->collector_wake.load(std::memory_order_seq_cst);
      if (cur == seen) {
        shm::wait_raw(&g->collector_wake, seen, -1);
        g->collector_sleeping.store(0, std::memory_order_relaxed);
        continue;
      }
      g->collector_sleeping.store(0, std::memory_order_relaxed);
    }
    seen = cur;
    if (g->collector_stop.load(std::memory_order_acquire) != 0) return nullptr;
    if (!threshold_reached_unlocked()) continue;
    reclaim_dead_remote();
    if (uint64_t tok = claim_threshold_collect()) collect_unlocked(tok, true);
  }
}

bool retain(int i, bool* is_immutable = nullptr) {
  shm::Hold h(g->lock);
  if (i <= 0 || i >= kEntries || !g->entries[i].used) return false;
  add_ref_locked(i);
  if (is_immutable) *is_immutable = g->entries[i].immutable;
  return true;
}

uint32_t port_for(int i, int prot = 7) {
  return ipc::kobject_port(mig::Kobj::kMemEntry,
                           static_cast<uint64_t>(i) | static_cast<uint64_t>(~prot & 7) << 32);
}

void reclaim_dead_remote() {
  if (!g) return;
  for (int i = 0; i < kRemoteMaps; ++i) {
    RemoteMap& rm = g->remote[i];
    if (rm.state.load(std::memory_order_acquire) != 1) continue;
    int target = rm.target_task.load(std::memory_order_relaxed);
    if (ipc::pid_of_task(target) >= 0) continue;
    uint32_t exp = 1;
    if (rm.state.compare_exchange_strong(exp, 2, std::memory_order_acq_rel)) {
      if (rm.target_task.load(std::memory_order_relaxed) == target) {
        int32_t eid = rm.entry_id;
        rm.state.store(0, std::memory_order_release);
        if (eid > 0 && eid < kEntries) drop_ref(eid);
      } else {
        rm.state.store(1, std::memory_order_release);
      }
    }
  }
}

void clear_code_cache(uint64_t addr, uint64_t len) {
  static const bool host_pages = sysconf(_SC_PAGESIZE) == static_cast<long>(kHostPage);
  unsigned char in[1024];
  const uint64_t end = addr + len;
  uint64_t run = addr;
  uint64_t at = addr;
  const auto flush = [&] {
    if (run < at) __builtin___clear_cache(reinterpret_cast<char*>(run), reinterpret_cast<char*>(at));
  };
  while (at < end) {
    const uint64_t n = std::min<uint64_t>(end - at, sizeof in * kHostPage);
    const bool known = host_pages && !(at & (kHostPage - 1)) && ::mincore(reinterpret_cast<void*>(at), n, in) == 0;
    if (!known) {
      at += n;
      continue;
    }
    for (uint64_t k = 0; k < n; k += kHostPage) {
      const uint64_t page = std::min(kHostPage, n - k);
      if (!(in[k / kHostPage] & 1)) {
        flush();
        run = at + page;
      }
      at += page;
    }
  }
  flush();
}

int stage_private_from_fd(int fd, uint64_t len, uint64_t offset, int prot, void** out) {
  void* staging = mmap(nullptr, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (staging == MAP_FAILED) return kKernResourceShortage;
  for (uint64_t done = 0; done < len;) {
    ssize_t got = pread(fd, static_cast<uint8_t*>(staging) + done, len - done,
                        static_cast<off_t>(offset + done));
    if (got <= 0) {
      if (got < 0 && errno == EINTR) continue;
      munmap(staging, len);
      return kKernResourceShortage;
    }
    done += static_cast<uint64_t>(got);
  }
  if (prot & PROT_EXEC)
    __builtin___clear_cache(static_cast<char*>(staging), static_cast<char*>(staging) + len);
  if (mprotect(staging, len, prot) != 0) {
    munmap(staging, len);
    return kKernProtectionFailure;
  }
  *out = staging;
  return 0;
}

int install_staged(uint64_t* addr, uint64_t len, uint64_t mask, uint32_t flags, int prot, void* tmp) {
  int kr = vm::map_staged(addr, len, mask, flags, prot, tmp);
  if (kr) munmap(tmp, len);
  else if (prot & PROT_EXEC)
    __builtin___clear_cache(reinterpret_cast<char*>(*addr), reinterpret_cast<char*>(*addr + len));
  return kr;
}

bool exec_denied(int err) { return err == EACCES || err == EPERM; }

int probe_exec(int fd, int prot, bool use_private) {
  void* p = mmap(nullptr, vm::kPage, prot, use_private ? MAP_PRIVATE : MAP_SHARED, fd, 0);
  if (p == MAP_FAILED) return exec_denied(errno) ? kKernProtectionFailure : 3;
  munmap(p, vm::kPage);
  return 0;
}

bool map_private_from_fd(int fd, uint64_t addr, uint64_t len, uint64_t offset, int prot) {
  void* staging;
  if (stage_private_from_fd(fd, len, offset, prot, &staging)) return false;
  void* moved = mremap(staging, len, len, MREMAP_MAYMOVE | MREMAP_FIXED,
                       reinterpret_cast<void*>(addr));
  if (moved == MAP_FAILED) {
    munmap(staging, len);
    return false;
  }
  {
    LocalGuard lg;
    remove_overlap_locked(addr, addr + len);
  }
  bump_maps_gen(addr, addr + len);
  if (prot & PROT_EXEC)
    __builtin___clear_cache(reinterpret_cast<char*>(addr), reinterpret_cast<char*>(addr + len));
  return true;
}

bool realize_remote_map(int32_t eid, uint64_t addr, uint64_t len, uint64_t offset, int prot,
                        bool use_private) {
  char p[path::kMax + 64];
  file_of(eid, p, sizeof p);
  int fd = open(p, use_private ? (O_RDONLY | O_CLOEXEC) : (O_RDWR | O_CLOEXEC));
  if (fd < 0 && !use_private) fd = open(p, O_RDONLY | O_CLOEXEC);
  if (fd < 0) return false;
  void* r = mmap(reinterpret_cast<void*>(addr), len, prot,
                 (use_private ? MAP_PRIVATE : MAP_SHARED) | MAP_FIXED, fd,
                 static_cast<off_t>(offset));
  if (r != MAP_FAILED) {
    close(fd);
    if (prot & PROT_EXEC)
      clear_code_cache(addr, len);
    vm::mark(addr, len, true);
    bump_maps_gen(addr, addr + len);
    return true;
  }
  if (use_private && (prot & PROT_EXEC) && exec_denied(errno)) {
    bool ok = map_private_from_fd(fd, addr, len, offset, prot);
    close(fd);
    if (!ok) return false;
    vm::mark(addr, len, true);
    return true;
  }
  close(fd);
  return false;
}

bool publish_split_remote(int target_task, int32_t eid, int32_t prot, uint64_t addr, uint64_t len,
                          uint64_t offset, bool imm) {
  for (int pass = 0; pass < 2; ++pass) {
    if (pass == 1) reclaim_dead_remote();
    shm::Hold h(g->lock);
    int start_idx = g->remote_hint % kRemoteMaps;
    if (start_idx < 0) start_idx = 0;
    for (int j = 0; j < kRemoteMaps; ++j) {
      int cand = (start_idx + j) % kRemoteMaps;
      if (g->remote[cand].state.load(std::memory_order_acquire) != 0) continue;
      g->remote_hint = (cand + 1) % kRemoteMaps;
      add_ref_locked(eid);
      RemoteMap& nrm = g->remote[cand];
      nrm.state.store(3, std::memory_order_relaxed);
      nrm.target_task.store(target_task, std::memory_order_relaxed);
      nrm.entry_id = eid;
      nrm.prot = prot;
      nrm.addr.store(addr, std::memory_order_relaxed);
      nrm.end.store(addr + len, std::memory_order_relaxed);
      nrm.offset = offset;
      nrm.immutable = imm;
      nrm.state.store(1, std::memory_order_release);
      return true;
    }
  }
  return false;
}

int new_backing(uint64_t len, int* index, bool immutable, Ledger ledger = Ledger::kNone,
                bool reserved = false) {
  if (threshold_reached_unlocked() && !request_async_collect()) {
    reclaim_dead_remote();
    if (uint64_t tok = claim_threshold_collect()) collect_unlocked(tok);
  }
  int idx = -1;
  for (int pass = 0; pass < 2 && idx < 0; ++pass) {
    if (pass == 1) {
      reclaim_dead_remote();
      collect_unlocked();
    }
    shm::Hold h(g->lock);
    init_thresholds_locked();
    for (int i = 1; i < kEntries; ++i)
      if (!g->entries[i].used) {
        Entry& e = g->entries[i];
        e.used = true;
        e.immutable = immutable;
        e.reserved = reserved;
        e.owner = static_cast<int32_t>(getpid());
        e.backing = 0;
        e.base = 0;
        e.size = len;
        e.file_size.store(len, std::memory_order_relaxed);
        e.ref_state.store(1, std::memory_order_release);
        e.ledger = ledger;
        ++e.gen;
        idx = i;
        break;
      }
    if (idx >= 0) g->used.fetch_add(1, std::memory_order_relaxed);
  }
  if (idx < 0) {
    logf("ikernel: out of memory entries");
    errno = ENOMEM;
    return -1;
  }
  char p[path::kMax + 64];
  file_of(idx, p, sizeof p);
  constexpr int kFlags = O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC;
  int fd = open(p, kFlags, 0600);
  if (fd < 0 && errno == ENOENT) {
    mkdir(path::shm_dir(), 0777);
    fd = open(p, kFlags, 0600);
  }
  if (fd < 0 || ftruncate(fd, static_cast<off_t>(len)) != 0) {
    int err = errno;
    logf("ikernel: memory entry %d of %llu bytes: %s", idx, (unsigned long long)len, strerror(err));
    if (fd >= 0) close(fd);
    discard_new_entry(idx);
    errno = err;
    return -1;
  }
  *index = idx;
  return fd;
}

int snapshot_entry(int file_id, uint64_t offset, uint64_t len) {
  int src = fd_for(file_id, true);
  if (src < 0) return -1;
  int idx = -1;
  int dst = new_backing(len, &idx, true);
  if (dst >= 0) {
    off_t pos = static_cast<off_t>(offset);
    while (len) {
      ssize_t n = sendfile(dst, src, &pos, len);
      if (n < 0 && errno == EINTR) continue;
      if (n <= 0) break;
      len -= static_cast<uint64_t>(n);
    }
    close(dst);
    if (len) {
      shm::Hold h(g->lock);
      free_entry(idx);
      idx = -1;
    }
  }
  close(src);
  return idx;
}

template <typename Fault>
int read_guest_bytes(void* dst, uint64_t src, uint64_t len, Fault fault) {
  const pid_t self = getpid();
  uint64_t off = 0;
  while (off < len) {
    uint64_t rem = len - off;
    struct iovec local{static_cast<uint8_t*>(dst) + off, rem};
    struct iovec remote{reinterpret_cast<void*>(src + off), rem};
    ssize_t got = process_vm_readv(self, &local, 1, &remote, 1, 0);
    if (got > 0) {
      off += static_cast<uint64_t>(got);
      continue;
    }
    if (int kr = fault(src + off, got < 0 ? errno : EFAULT); kr) return kr;
    const uint64_t skip = std::min(len - off, kHostPage - ((src + off) & (kHostPage - 1)));
    memset(static_cast<uint8_t*>(dst) + off, 0, skip);
    off += skip;
  }
  return 0;
}

void safe_copy_from_guest(void* dst, uint64_t src, uint64_t len, int log_idx) {
  read_guest_bytes(dst, src, len, [&](uint64_t addr, int) {
    ILOG(kVm, "memory entry %d: page %#llx unreadable, left zero", log_idx,
         (unsigned long long)addr);
    return 0;
  });
}

struct MapInfo {
  uint64_t lo, hi, offset;
  int prot;
  bool shared;
  char path[path::kMax];
};

template <typename Visit>
void visit_maps(uint64_t addr, Visit visit, bool need_name = true) {
  int fd = open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
  if (fd < 0) return;
  scan_maps_fd(fd, addr, visit, 0, need_name);
  close(fd);
}

bool map_info(uint64_t addr, MapInfo* out) {
  bool found = false;
  visit_maps(addr, [&](uint64_t lo, uint64_t hi, uint64_t off, int prot, bool shared, const char* p) {
    if (lo <= addr) {
      out->lo = lo;
      out->hi = hi;
      out->offset = off;
      out->prot = prot;
      out->shared = shared;
      while (*p == ' ') ++p;
      size_t plen = strlen(p);
      if (plen >= sizeof out->path) plen = sizeof out->path - 1;
      memcpy(out->path, p, plen);
      out->path[plen] = '\0';
      found = true;
    }
    return false;
  });
  return found;
}

bool find_local_covering(uint64_t addr, uint64_t len, LocalMap* out) {
  if (g_local_count.load(std::memory_order_relaxed) == 0) return false;
  LocalGuard lg;
  for (int i = 0; i < g_local_used; ++i) {
    const LocalMap& m = g_local[i];
    if (m.entry_id > 0 && m.lo <= addr && addr + len <= m.hi) {
      *out = m;
      return true;
    }
  }
  return false;
}

struct SnapshotBacking {
  SnapshotBacking() = default;
  SnapshotBacking(const SnapshotBacking&) = delete;
  SnapshotBacking& operator=(const SnapshotBacking&) = delete;
  ~SnapshotBacking() { if (entry_id > 0) port_gone(static_cast<uint64_t>(entry_id)); }
  int entry_id = 0;
  uint64_t file_off = 0;
};

bool find_snapshot_locked(uint64_t addr, uint64_t len, int* id, uint64_t* offset) {
  const uint64_t end = addr + len;
  uint64_t covered = 0, file_off = 0;
  int entry_id = 0;
  for (int i = 0; i < g_local_used; ++i) {
    const LocalMap& m = g_local[i];
    if (m.hi <= addr || m.lo >= end) continue;
    if (m.entry_id <= 0 || !m.cow_ro || !m.immutable || m.shared) return false;
    const uint64_t lo = std::max(addr, m.lo), hi = std::min(end, m.hi);
    const uint64_t off = m.file_off + (lo - m.lo), before = lo - addr;
    if (off < before) return false;
    if (!covered) {
      entry_id = m.entry_id;
      file_off = off - before;
    } else if (m.entry_id != entry_id || off - before != file_off) return false;
    covered += hi - lo;
    if (covered == len) {
      *id = entry_id;
      *offset = file_off;
      return true;
    }
  }
  return false;
}

bool find_local_snapshot(uint64_t addr, uint64_t len, SnapshotBacking* out) {
  int id = 0;
  uint64_t offset = 0;
  {
    LocalGuard lg;
    if (g_cow_count.load(std::memory_order_relaxed) == 0) return false;
    if (!find_snapshot_locked(addr, len, &id, &offset)) return false;
  }
  bool immutable = false;
  if (!retain(id, &immutable)) return false;
  SnapshotBacking pin;
  pin.entry_id = id;
  if (!immutable) return false;
  {
    LocalGuard lg;
    int current_id = 0;
    uint64_t current_offset = 0;
    if (!find_snapshot_locked(addr, len, &current_id, &current_offset) ||
        current_id != id || current_offset != offset) return false;
  }
  out->entry_id = id;
  out->file_off = offset;
  pin.entry_id = 0;
  return true;
}

bool writable_cow_range(uint64_t addr, uint64_t end) {
  if (g_cow_count.load(std::memory_order_relaxed) == 0) return false;
  LocalGuard lg;
  while (addr < end) {
    uint64_t next = addr;
    for (int i = 0; i < g_local_used; ++i) {
      const LocalMap& m = g_local[i];
      if (m.cow_ro && (m.orig_prot & PROT_WRITE) && m.lo <= addr && m.hi > addr) {
        next = m.hi;
        break;
      }
    }
    if (next == addr) return false;
    addr = next;
  }
  return true;
}

enum class CopyTarget { kBytes, kSnapshot };

int mapping_access_failure(uint64_t addr, int prot) {
  if (prot == PROT_NONE && vm::is_free(vm::round_down(addr), vm::kPage)) return kKernInvalidAddress;
  return kKernProtectionFailure;
}

bool snapshot_prot(int prot) { return (prot & PROT_READ) && !(prot & PROT_EXEC); }

int classify_copy_target(uint64_t dst, uint64_t size, CopyTarget* target, int* prot) {
  LocalMap local;
  if (find_local_covering(dst, size, &local)) {
    if (!(local.orig_prot & PROT_WRITE)) return kKernProtectionFailure;
    *target = local.shared || !snapshot_prot(local.orig_prot) ? CopyTarget::kBytes : CopyTarget::kSnapshot;
    *prot = local.orig_prot;
    return 0;
  }

  const uint64_t end = dst + size;
  for (int attempt = 0;; ++attempt) {
    uint64_t addr = dst, denied = 0;
    int kr = kKernInvalidAddress;
    visit_maps(dst, [&](uint64_t lo, uint64_t hi, uint64_t, int host_prot, bool shared, const char*) {
      if (lo > addr) return false;
      const uint64_t next = std::min(hi, end);
      const bool writable = (host_prot & PROT_WRITE) || writable_cow_range(addr, next) ||
                            gpu::is_watched_writable(addr, next);
      if (!writable) {
        denied = addr;
        kr = mapping_access_failure(addr, host_prot);
        return false;
      }
      if (next < end) {
        addr = next;
        return true;
      }
      const bool whole = addr == dst && !shared && (host_prot & PROT_WRITE) && snapshot_prot(host_prot);
      *target = whole ? CopyTarget::kSnapshot : CopyTarget::kBytes;
      *prot = host_prot;
      kr = 0;
      return false;
    }, false);
    if (kr == kKernProtectionFailure && attempt < 2 && vm::write_held(denied)) continue;
    return kr;
  }
}

int stage_source(void* bytes, uint64_t src, uint64_t size) {
  uint64_t file_end = 0;
  return read_guest_bytes(bytes, src, size, [&](uint64_t addr, int error) {
    if (error != EFAULT) return error == ENOMEM ? kKernResourceShortage : kKernInvalidAddress;
    if (addr < file_end) return 0;

    MapInfo mi;
    if (!map_info(addr, &mi)) return kKernInvalidAddress;
    if (!(mi.prot & PROT_READ)) return mapping_access_failure(addr, mi.prot);
    if (mi.path[0] != '/') return kKernInvalidAddress;
    file_end = mi.hi;
    return 0;
  });
}

int write_fault_reason(uint64_t addr) {
  MapInfo mi;
  if (!map_info(addr, &mi) || mi.lo > addr) return kKernInvalidAddress;
  if (logical_prot(addr, mi.prot) & PROT_WRITE) return kKernInvalidAddress;
  return mapping_access_failure(addr, mi.prot);
}

int write_guest_bytes(uint64_t dst, const void* from, uint64_t size) {
  const pid_t self = getpid();
  uint64_t off = 0;
  int retries = 0;
  while (off < size) {
    struct iovec target{reinterpret_cast<void*>(dst + off), size - off};
    struct iovec source{const_cast<uint8_t*>(static_cast<const uint8_t*>(from) + off), size - off};
    ssize_t got = process_vm_readv(self, &target, 1, &source, 1, 0);
    if (got > 0) {
      off += static_cast<uint64_t>(got);
      retries = 0;
      continue;
    }
    if (got < 0 && errno == ENOMEM) return kKernResourceShortage;
    if (retries++ < 3 && (vm::write_held(dst + off) || prepare_write(dst + off, size - off))) continue;
    return write_fault_reason(dst + off);
  }
  return 0;
}

bool writable_now(uint64_t addr, uint64_t len) {
  constexpr int kMadvPopulateWrite = 23;
  const uint64_t lo = addr & ~(kHostPage - 1);
  const uint64_t hi = (addr + len + kHostPage - 1) & ~(kHostPage - 1);
  const int saved_errno = errno;
  const bool ok = madvise(reinterpret_cast<void*>(lo), hi - lo, kMadvPopulateWrite) == 0;
  errno = saved_errno;
  return ok;
}

bool can_store(uint64_t addr) {
  auto* word = reinterpret_cast<uint32_t*>(addr);
  uint32_t seen = 0;
  for (int faults = 0;;) {
    const int r = idroid_guest_cas32(word, &seen, seen);
    if (r > 0) return true;
    if (r < 0 && ++faults >= 2) return false;
  }
}

uint64_t unwritten_copy(uint64_t lo, uint64_t hi) {
  if (g_cow_count.load(std::memory_order_relaxed) == 0) return hi;
  LocalGuard lg;
  for (int i = 0; i < g_local_used; ++i) {
    const LocalMap& m = g_local[i];
    if (m.cow_ro && (m.orig_prot & PROT_WRITE) && m.lo < hi && m.hi > lo) hi = std::max(m.lo, lo);
  }
  return hi;
}

int zero_refusal(uint64_t addr, int prot, bool shared, const char* path) {
  if (!(logical_prot(addr, prot) & PROT_WRITE)) return mapping_access_failure(addr, prot);
  while (*path == ' ') ++path;
  if (*path != '/') return 0;
  if (!strncmp(path, "/dev/", 5) || !strncmp(path, "/memfd:", 7) || !strncmp(path, "/dmabuf", 7) ||
      (strstr(path, "/.ikernel-shm/") && !strstr(path, loader::kDyldTextName)))
    return 0;
  return shared ? kKernProtectionFailure : kKernNoAccess;
}

int zero_refused_at(uint64_t addr) {
  MapInfo mi;
  if (!map_info(addr, &mi)) return kKernInvalidAddress;
  const int kr = zero_refusal(addr, mi.prot, mi.shared, mi.path);
  return kr ? kr : kKernInvalidAddress;
}

bool give_back_shared(uint64_t lo, uint64_t hi, const char* path) {
  while (*path == ' ') ++path;
  if (strncmp(path, "/dev/zero", 9)) return false;
  for (uint64_t at = lo; at < hi; at += kHostPage)
    if (!can_store(at)) return false;
  return madvise(reinterpret_cast<void*>(lo), hi - lo, MADV_REMOVE) == 0;
}

int zero_mappings(uint64_t lo, uint64_t hi) {
  static const uint8_t zeroes[vm::kPage] = {};
  uint64_t at = lo;
  int kr = kKernInvalidAddress;
  visit_maps(lo, [&](uint64_t map_lo, uint64_t map_hi, uint64_t, int prot, bool shared, const char* path) {
    kr = map_lo > at ? kKernInvalidAddress : zero_refusal(at, prot, shared, path);
    const uint64_t end = std::min(map_hi, hi);
    if (!kr && shared && give_back_shared(at, end, path)) at = end;
    while (!kr && at < end) {
      const uint64_t n = std::min(vm::round_down(at) + vm::kPage, end) - at;
      for (uint64_t o = 0; !kr && o < n; o += kHostPage)
        if (!can_store(at + o)) kr = kKernInvalidAddress;
      if (!kr) kr = write_guest_bytes(at, zeroes, n);
      at += n;
    }
    return !kr && at < hi;
  });
  if (!kr && at < hi) return kKernInvalidAddress;
  return kr;
}

alignas(kHostPage) uint8_t g_copy_stage[512 << 10];
std::atomic_flag g_copy_busy = ATOMIC_FLAG_INIT;

int copy_bytes(uint64_t src, uint64_t size, uint64_t dst, bool dst_checked) {
  constexpr uint64_t kStackStage = 16 << 10;
  alignas(16) uint8_t on_stack[kStackStage];
  uint8_t* bytes;
  if (size <= kStackStage) {
    bytes = on_stack;
  } else if (size <= sizeof g_copy_stage && !g_copy_busy.test_and_set(std::memory_order_acquire)) {
    bytes = g_copy_stage;
  } else {
    void* m = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (m == MAP_FAILED) return kKernResourceShortage;
    bytes = static_cast<uint8_t*>(m);
  }
  int kr = stage_source(bytes, src, size);
  const bool one_page = !((dst ^ (dst + size - 1)) & ~(kHostPage - 1));
  if (!kr) prepare_write(dst, size);
  if (!kr && !dst_checked && !one_page && !writable_now(dst, size)) {
    CopyTarget target;
    int prot;
    kr = classify_copy_target(dst, size, &target, &prot);
  }
  if (!kr) kr = write_guest_bytes(dst, bytes, size);
  if (bytes == g_copy_stage) g_copy_busy.clear(std::memory_order_release);
  else if (bytes != on_stack) munmap(bytes, size);
  return kr;
}

bool begin_cow_guard(uint64_t addr, uint64_t len, int orig_prot) {
  if (orig_prot & PROT_EXEC) return false;
  LocalGuard lg;
  const uint64_t end = addr + len;
  for (int i = 0; i < g_local_used; ++i) {
    if (g_local[i].cow_ro && g_local[i].lo < end && g_local[i].hi > addr) return false;
  }
  vm::note_cache_data_change(addr, len);
  remove_overlap_locked(addr, end);
  LocalMap m{addr, end, 0, 0, orig_prot, true, false, true};
  if (!insert_slot_locked(m)) return false;
  if (orig_prot & PROT_WRITE) {
    if (mprotect(reinterpret_cast<void*>(addr), len, orig_prot & ~PROT_WRITE) != 0) {
      remove_overlap_locked(addr, end);
      return false;
    }
  }
  bump_maps_gen();
  return true;
}

bool commit_cow_guard(uint64_t addr, uint64_t len, int idx, int fd, int orig_prot) {
  LocalGuard lg;
  int slot = -1;
  for (int i = 0; i < g_local_used; ++i) {
    if (g_local[i].lo == addr && g_local[i].hi == addr + len && g_local[i].entry_id == 0 && g_local[i].cow_ro) {
      slot = i;
      break;
    }
  }
  if (slot < 0) return false;
  int ro_prot = orig_prot & ~PROT_WRITE;
  void* r = mmap(reinterpret_cast<void*>(addr), len, ro_prot, MAP_PRIVATE | MAP_FIXED, fd, 0);
  if (r == MAP_FAILED) {
    erase_slot_locked(slot);
    if (orig_prot & PROT_WRITE) mprotect(reinterpret_cast<void*>(addr), len, orig_prot);
    bump_maps_gen();
    return false;
  }
  g_local[slot].entry_id = idx;
  g_local[slot].file_off = 0;
  g_local[slot].immutable = true;
  bump_maps_gen();
  return true;
}

void abort_cow_guard(uint64_t addr, uint64_t len) {
  LocalGuard lg;
  for (int i = 0; i < g_local_used; ++i) {
    if (g_local[i].lo == addr && g_local[i].hi == addr + len && g_local[i].entry_id == 0 && g_local[i].cow_ro) {
      int orig = g_local[i].orig_prot;
      erase_slot_locked(i);
      if (orig & PROT_WRITE) mprotect(reinterpret_cast<void*>(addr), len, orig);
      bump_maps_gen();
      return;
    }
  }
}

bool copy_sparse_snapshot(void* dst, uint64_t src, uint64_t len, int idx, const MapInfo& mi) {
  const auto anonymous = [](const MapInfo& m) {
    return !m.shared && (!m.path[0] || !strncmp(m.path, "[anon:", 6));
  };
  if (!anonymous(mi)) return false;
  const long raw_page = sysconf(_SC_PAGESIZE);
  if (raw_page <= 0) return false;
  const uint64_t page = static_cast<uint64_t>(raw_page);
  if ((src | len) & (page - 1)) return false;
  int pm = open("/proc/self/pagemap", O_RDONLY | O_CLOEXEC);
  if (pm < 0) return false;
  const uint64_t gen = g_maps_gen.load(std::memory_order_acquire);
  constexpr size_t kBatch = 256;
  constexpr uint64_t kPopulated = (1ull << 63) | (1ull << 62);
  uint64_t pages[kBatch];
  bool ok = true, skipped = false;
  for (uint64_t base = 0; base < len / page && ok;) {
    const size_t count = static_cast<size_t>(std::min<uint64_t>(kBatch, len / page - base));
    size_t got = 0;
    while (got < count * sizeof(uint64_t)) {
      const ssize_t n = pread(pm, reinterpret_cast<uint8_t*>(pages) + got,
                              count * sizeof(uint64_t) - got,
                              static_cast<off_t>((src / page + base) * sizeof(uint64_t) + got));
      if (n < 0 && errno == EINTR) continue;
      if (n <= 0) {
        ok = false;
        break;
      }
      got += static_cast<size_t>(n);
    }
    if (!ok) break;
    for (size_t i = 0; i < count;) {
      if (!(pages[i] & kPopulated)) {
        skipped = true;
        ++i;
        continue;
      }
      size_t end = i + 1;
      while (end < count && (pages[end] & kPopulated)) ++end;
      const uint64_t off = (base + i) * page;
      safe_copy_from_guest(static_cast<uint8_t*>(dst) + off, src + off, (end - i) * page, idx);
      i = end;
    }
    base += count;
  }
  close(pm);
  if (!ok || !skipped) return ok;

  MapInfo now;
  if (!map_info(src, &now) || now.lo > src || now.hi < src + len || !anonymous(now) ||
      now.prot != (mi.prot & ~PROT_WRITE)) return false;
  LocalGuard lg;
  if (g_maps_gen.load(std::memory_order_acquire) != gen) return false;
  for (int i = 0; i < g_local_used; ++i) {
    const LocalMap& m = g_local[i];
    if (m.lo == src && m.hi == src + len && !m.entry_id && m.cow_ro &&
        m.orig_prot == mi.prot) return true;
  }
  return false;
}

int new_view(int backing_id, uint64_t base_off, uint64_t len, int imm_filter) {
  if (threshold_reached_unlocked() && !request_async_collect()) reclaim_dead_remote();
  int root_id = -1;
  uint64_t root_off = 0;
  bool root_immutable = false;
  Ledger root_ledger = Ledger::kNone;
  bool need_collect = false;
  {
    shm::Hold h(g->lock);
    if (backing_id <= 0 || backing_id >= kEntries || !g->entries[backing_id].used) return -1;
    const Entry& src = g->entries[backing_id];
    if (len == 0 || base_off > src.size || len > src.size - base_off) return -1;
    if (src.base > UINT64_MAX - base_off) return -1;
    root_id = src.backing > 0 ? src.backing : backing_id;
    root_off = src.base + base_off;
    if (root_id <= 0 || root_id >= kEntries || !g->entries[root_id].used) return -1;
    const Entry& root = g->entries[root_id];
    if (root_off > root.size || len > root.size - root_off) return -1;
    if (imm_filter == 0 && root.immutable) return -1;
    if (imm_filter == 1 && !root.immutable) return -1;
    add_ref_locked(root_id);
    if (root_off == 0 && len == root.size) return root_id;
    root_immutable = root.immutable;
    root_ledger = root.ledger;
    need_collect = threshold_reached_locked();
  }
  if (need_collect && !request_async_collect()) {
    if (uint64_t tok = claim_threshold_collect()) collect_unlocked(tok);
  }
  int idx = -1;
  for (int pass = 0; pass < 2 && idx < 0; ++pass) {
    if (pass == 1) {
      reclaim_dead_remote();
      collect_unlocked();
    }
    shm::Hold h(g->lock);
    for (int i = 1; i < kEntries; ++i)
      if (!g->entries[i].used) {
        Entry& e = g->entries[i];
        e.used = true;
        e.immutable = root_immutable;
        e.reserved = false;
        e.owner = static_cast<int32_t>(getpid());
        e.backing = root_id;
        e.base = root_off;
        e.size = len;
        e.file_size.store(0, std::memory_order_relaxed);
        e.ref_state.store(1, std::memory_order_release);
        e.ledger = root_ledger;
        ++e.gen;
        idx = i;
        break;
      }
    if (idx >= 0) g->used.fetch_add(1, std::memory_order_relaxed);
  }
  if (idx < 0) {
    drop_ref(root_id);
    logf("ikernel: out of memory entries");
    return -1;
  }
  return idx;
}

}

void init() { ensure_table(); }

void start_collector() {
  ensure_table();
  const int32_t self = static_cast<int32_t>(getpid());
  int32_t expected = 0;
  if (!g->collector_pid.compare_exchange_strong(expected, -1, std::memory_order_acq_rel)) return;
  g->collector_stop.store(0, std::memory_order_release);
  if (create_host_thread(&g_collector_thread, nullptr, collector_main, nullptr) == 0) {
    g_collector_owner_pid = self;
    g->collector_pid.store(self, std::memory_order_release);
  } else {
    g->collector_pid.store(0, std::memory_order_release);
  }
}

void stop_collector() {
  if (!g || g_collector_owner_pid != getpid()) return;
  g->collector_pid.store(0, std::memory_order_release);
  g->collector_stop.store(1, std::memory_order_seq_cst);
  g->collector_wake.fetch_add(1, std::memory_order_seq_cst);
  shm::futex_wake_one(&g->collector_wake);
  pthread_join(g_collector_thread, nullptr);
  g_collector_owner_pid = 0;
  g->collector_stop.store(0, std::memory_order_release);
}

namespace {

bool try_procmap_point(int fd, uint64_t start, uint64_t glo, uint64_t ghi, Region* out,
                       bool* found, bool* need_snapshot) {
  *found = false;
  *need_snapshot = false;
  if (!procmap_query_enabled().load(std::memory_order_relaxed)) return false;
  uint64_t cur = start;
  for (;;) {
    struct procmap_query q{};
    q.size = sizeof(q);
    q.query_flags = PROCMAP_QUERY_COVERING_OR_NEXT_VMA;
    q.query_addr = cur;
    int r;
    do {
      r = ioctl(fd, PROCMAP_QUERY, &q);
    } while (r < 0 && errno == EINTR);
    if (r < 0) {
      if (errno == ENOENT) return true;
      if (errno == ENOTTY || errno == ENOSYS || errno == EOPNOTSUPP || errno == EINVAL ||
          errno == EACCES || errno == EPERM) {
        procmap_query_enabled().store(false, std::memory_order_relaxed);
      }
      return false;
    }
    if (q.vma_start >= ghi) return true;
    const int prot = ((q.vma_flags & PROCMAP_QUERY_VMA_READABLE) ? PROT_READ : 0) |
                     ((q.vma_flags & PROCMAP_QUERY_VMA_WRITABLE) ? PROT_WRITE : 0) |
                     ((q.vma_flags & PROCMAP_QUERY_VMA_EXECUTABLE) ? PROT_EXEC : 0);
    if (prot == 0) {
      if (q.vma_end <= cur) return true;
      cur = q.vma_end;
      continue;
    }
    const uint64_t clo = q.vma_start < glo ? glo : q.vma_start;
    const uint64_t hi = q.vma_end;
    const bool shared = (q.vma_flags & PROCMAP_QUERY_VMA_SHARED) != 0;
    const uint64_t dev = (static_cast<uint64_t>(q.dev_major) << 32) | q.dev_minor;
    const uint64_t inode = q.inode;
    if (((clo | hi) & (vm::kPage - 1)) != 0) {
      *need_snapshot = true;
      return true;
    }
    if (!shared && inode != 0 && q.vma_offset >= vm::kPage && clo >= glo + vm::kPage) {
      struct procmap_query prev{};
      prev.size = sizeof(prev);
      prev.query_flags = PROCMAP_QUERY_COVERING_OR_NEXT_VMA;
      prev.query_addr = clo - vm::kPage;
      int pr;
      do {
        pr = ioctl(fd, PROCMAP_QUERY, &prev);
      } while (pr < 0 && errno == EINTR);
      if (pr == 0) {
        const uint64_t pdev = (static_cast<uint64_t>(prev.dev_major) << 32) | prev.dev_minor;
        if ((prev.vma_end & (vm::kPage - 1)) != 0 && prev.inode == inode && pdev == dev) {
          *need_snapshot = true;
          return true;
        }
      }
    }
    *out = {clo, hi, q.vma_offset, prot, shared, dev, inode};
    *found = true;
    return true;
  }
}

bool read_maps_snapshot(int fd, uint64_t glo, uint64_t ghi, std::vector<Region>* regs) {
  regs->clear();
  MapsReader reader(0, glo, ghi);
  char* chunk = maps_scratch().chunk;
  constexpr size_t kChunkCap = sizeof(maps_scratch().chunk);
  bool done = false;
  while (!done) {
    const ssize_t got = read(fd, chunk, kChunkCap);
    if (got < 0) {
      if (errno == EINTR) continue;
      regs->clear();
      return false;
    }
    if (got == 0) break;
    done = reader.take_all(chunk, static_cast<size_t>(got),
                           [&](uint64_t lo, uint64_t hi, uint64_t off, int prot, bool shared) {
                             regs->push_back({lo, hi, off, prot, shared, reader.dev, reader.inode});
                           });
  }
  coalesce_subpage_tails(*regs);
  return true;
}

bool host_region(uint64_t at, Region* out) {
  struct MapsSnap {
    uint64_t gen = 0;
    uint64_t single_gen = 0;
    uint64_t ghi = 0;
    pid_t pid = 0;
    int single_probes = 0;
    std::vector<Region> regs;
    std::vector<std::pair<uint64_t, uint64_t>> changed;
  };
  thread_local MapsSnap snap;
  auto catch_up = [](MapsSnap& s, uint64_t to) {
    constexpr size_t kMaxChanged = 32;
    if (to - s.gen > kMapsChanges) return false;
    for (uint64_t g = s.gen + 1; g <= to; ++g) {
      const MapsChange& c = g_maps_changes[g % kMapsChanges];
      const uint64_t before = c.gen.load(std::memory_order_acquire);
      const uint64_t lo = c.lo.load(std::memory_order_relaxed);
      const uint64_t hi = c.hi.load(std::memory_order_relaxed);
      std::atomic_thread_fence(std::memory_order_acquire);
      if (before != g || c.gen.load(std::memory_order_relaxed) != g) return false;
      if (lo == 0 && hi == UINT64_MAX) return false;
      if (s.changed.size() == kMaxChanged) {
        std::sort(s.changed.begin(), s.changed.end());
        auto gap = [&](size_t i) {
          const uint64_t end = s.changed[i].second, next = s.changed[i + 1].first;
          return next > end ? next - end : 0;
        };
        size_t best = 0;
        for (size_t i = 1; i + 1 < s.changed.size(); ++i)
          if (gap(i) < gap(best)) best = i;
        s.changed[best].second = std::max(s.changed[best].second, s.changed[best + 1].second);
        s.changed.erase(s.changed.begin() + static_cast<long>(best) + 1);
      }
      s.changed.emplace_back(lo, hi);
    }
    s.gen = to;
    return true;
  };

  const uint64_t glo = vm::guest_lo();
  const uint64_t ghi = vm::guest_hi();
  const uint64_t gen = g_maps_gen.load(std::memory_order_acquire);
  const pid_t pid = getpid();

  if (snap.gen != 0 && snap.gen != gen && snap.pid == pid && snap.ghi == ghi && !catch_up(snap, gen))
    snap.gen = 0;
  if (snap.gen != gen || snap.pid != pid || snap.ghi != ghi) {
    snap.changed.clear();
    const int fd = open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    if (procmap_query_enabled().load(std::memory_order_relaxed)) {
      if (snap.single_gen == gen && snap.pid == pid && snap.ghi == ghi) {
        ++snap.single_probes;
      } else {
        snap.gen = 0;
        snap.single_gen = gen;
        snap.pid = pid;
        snap.ghi = ghi;
        snap.single_probes = 1;
      }
      if (snap.single_probes <= 4) {
        bool found = false, need_snapshot = false;
        const uint64_t start = at > glo ? at : glo;
        if (try_procmap_point(fd, start, glo, ghi, out, &found, &need_snapshot) && !need_snapshot) {
          close(fd);
          if (found) out->prot = logical_prot(out->lo, out->prot);
          return found;
        }
      }
    }
    const bool ok = read_maps_snapshot(fd, glo, ghi, &snap.regs);
    close(fd);
    if (!ok) {
      snap.gen = 0;
      return false;
    }
    snap.gen = gen;
    snap.ghi = ghi;
    snap.pid = pid;
  }

  auto it = std::upper_bound(snap.regs.begin(), snap.regs.end(), at,
                             [](uint64_t addr, const Region& r) { return addr < r.hi; });
  if (!snap.changed.empty()) {
    const uint64_t lo = it == snap.regs.end() ? at : std::min(at, it->lo);
    const uint64_t hi = it == snap.regs.end() ? ghi : it->hi;
    for (const auto& c : snap.changed)
      if (c.first <= hi && c.second >= lo) {
        snap.gen = 0;
        return host_region(at, out);
      }
  }
  if (it == snap.regs.end()) return false;
  *out = {it->lo, it->hi, it->offset, logical_prot(it->lo, it->prot), it->shared, it->dev, it->inode};
  return true;
}

bool noted_region(uint64_t at, Region* out) {
  Region r{};
  if (!g_regions.find(at, &r.lo, &r.hi)) return false;
  r.prot = PROT_READ | PROT_WRITE;
  *out = r;
  return true;
}

}

void coalesce_subpage_tails(std::vector<Region>& regs) {
  if (regs.size() < 2) return;
  size_t out = 0;
  for (size_t i = 0; i < regs.size(); ++i) {
    Region cur = regs[i];
    if (!cur.shared && cur.inode != 0 && (cur.hi & (vm::kPage - 1)) != 0 && i + 1 < regs.size()) {
      const uint64_t g_end = vm::round_up(cur.hi);
      Region& tail = regs[i + 1];
      if (!tail.shared && tail.inode == 0 && tail.lo == cur.hi && tail.offset == 0 &&
          tail.prot == cur.prot && tail.hi >= g_end) {
        cur.hi = g_end;
        if (tail.hi == g_end) {
          ++i;
          if (i + 1 < regs.size()) {
            const Region& rest = regs[i + 1];
            if (!rest.shared && rest.inode == cur.inode && rest.dev == cur.dev &&
                rest.lo == cur.hi && rest.prot == cur.prot &&
                (rest.hi & (vm::kPage - 1)) == 0 &&
                rest.offset == cur.offset + (rest.lo - cur.lo)) {
              cur.hi = rest.hi;
              ++i;
            }
          }
        } else {
          tail.lo = g_end;
        }
      }
    }
    regs[out++] = cur;
  }
  regs.resize(out);
}

bool region_from_maps_fd(int fd, uint64_t at, Region* out) {
  const uint64_t glo = vm::reserved_lo();
  const uint64_t ghi = vm::guest_hi();
  const uint64_t start = at > glo ? at : glo;
  bool found = false, need_snapshot = false;
  if (try_procmap_point(fd, start, glo, ghi, out, &found, &need_snapshot) && !need_snapshot) {
    return found;
  }
  MapsReader reader(glo, glo, ghi);
  char* chunk = maps_scratch().chunk;
  constexpr size_t kChunkCap = sizeof(maps_scratch().chunk);
  std::vector<Region> window;
  window.reserve(6);
  size_t seen_above = 0;
  bool done = false;
  while (!done) {
    const ssize_t got = read(fd, chunk, kChunkCap);
    if (got < 0) {
      if (errno == EINTR) continue;
      return false;
    }
    if (got == 0) break;
    done = reader.take_all(chunk, static_cast<size_t>(got),
                           [&](uint64_t lo, uint64_t hi, uint64_t off, int prot, bool shared) {
                             if (seen_above >= 3) return;
                             if (hi <= at) {
                               if (window.size() >= 2) window.erase(window.begin());
                               window.push_back(
                                   {lo, hi, off, prot, shared, reader.dev, reader.inode});
                               return;
                             }
                             window.push_back(
                                 {lo, hi, off, prot, shared, reader.dev, reader.inode});
                             ++seen_above;
                           });
    if (seen_above >= 3) break;
  }
  coalesce_subpage_tails(window);
  for (const Region& r : window) {
    if (r.hi > at) {
      *out = r;
      return true;
    }
  }
  return false;
}

bool region(uint64_t at, Region* out) {
  if (noted_region(at, out)) return true;
  if (!host_region(at, out)) return false;
  if (out->lo > at && noted_region(out->lo, out)) return true;
  g_regions.clip(out->lo > at ? out->lo : at, &out->lo, &out->hi);
  return true;
}

void port_gone(uint64_t data) {
  const uint64_t index = entry_index(data);
  if (!g || index == 0 || index >= kEntries) return;
  drop_ref(static_cast<int>(index));
}

void dead_counters(int32_t* entries, int64_t* bytes) {
  if (entries) *entries = g ? g->dead_entries.load(std::memory_order_acquire) : 0;
  if (bytes) *bytes = g ? g->dead_bytes.load(std::memory_order_acquire) : 0;
}

uint64_t backing_file_size(uint64_t index) {
  if (!g || index == 0 || index >= kEntries) return 0;
  shm::Hold h(g->lock);
  const Entry& e = g->entries[index];
  const int fid = e.used ? (e.backing > 0 ? e.backing : static_cast<int>(index)) : 0;
  if (fid <= 0 || fid >= kEntries || !g->entries[fid].used) return 0;
  return g->entries[fid].file_size.load(std::memory_order_acquire);
}

bool on_write_fault(uint64_t addr) {
  LocalGuard lg;
  for (int i = 0; i < g_local_used; ++i) {
    LocalMap& m = g_local[i];
    if (m.cow_ro && addr >= m.lo && addr < m.hi) {
      if (!(m.orig_prot & PROT_WRITE)) return false;
      uint64_t lo = m.lo, hi = m.hi;
      int prot = m.orig_prot;
      if (mprotect(reinterpret_cast<void*>(lo), hi - lo, prot) != 0) return false;
      record_completed_mapping(lo, hi, PROT_WRITE);
      erase_slot_locked(i);
      bump_maps_gen();
      return true;
    }
  }
  return retry_completed_mapping(addr, PROT_WRITE);
}

bool handle_write_fault(int sig, int si_code, uint64_t pc, uint64_t addr) {
  if (sig != SIGSEGV) return false;
  if (si_code != SEGV_ACCERR && si_code != SEGV_MAPERR) return false;
  if (pc == addr) return false;
  return on_write_fault(addr);
}

bool prepare_write(uint64_t addr, uint64_t len) {
  if (!len) return false;
  bool changed = gpu::prepare_write(addr, len);
  if (g_cow_count.load(std::memory_order_relaxed) == 0) return changed;
  uint64_t hi = addr + len;
  if (hi < addr) return changed;
  bool unguarded = false;
  LocalGuard lg;
  for (int i = g_local_used - 1; i >= 0; --i) {
    LocalMap& m = g_local[i];
    if (m.cow_ro && (m.orig_prot & PROT_WRITE) && m.lo < hi && m.hi > addr) {
      uint64_t mlo = m.lo, mhi = m.hi;
      int prot = m.orig_prot;
      if (mprotect(reinterpret_cast<void*>(mlo), mhi - mlo, prot) != 0) continue;
      record_completed_mapping(mlo, mhi, PROT_WRITE);
      erase_slot_locked(i);
      unguarded = true;
    }
  }
  if (unguarded) bump_maps_gen();
  return changed || unguarded;
}

void note_region(uint64_t addr, uint64_t len) { g_regions.add(addr, addr + vm::round_up(len)); }
void forget_region(uint64_t addr, uint64_t len) {
  g_regions.forget(addr, addr + len);
  g_fresh.forget(addr, addr + len);
}
void note_fresh(uint64_t addr, uint64_t len) { g_fresh.add(addr, addr + vm::round_up(len)); }

void on_unmap(uint64_t addr, uint64_t len) {
  if (!len) return;
  gpu::on_unmap(addr, len);
  bump_maps_gen(addr, addr + len);
  g_regions.forget(addr, addr + len);
  g_fresh.forget(addr, addr + len);
  isa_compat::forget(addr, len);
  uint64_t u0 = addr, u1 = addr + len;
  if (g && u0 < kRemoteHi && u1 > kRemoteLo) {
    int self_task = ipc::current_task();
    int waited_slot = -1;
    for (int i = 0; i < kRemoteMaps; ++i) {
      RemoteMap& rm = g->remote[i];
      uint32_t st = rm.state.load(std::memory_order_acquire);
      if (st != 1 && st != 2) continue;
      if (rm.target_task.load(std::memory_order_relaxed) != self_task) continue;
      uint64_t m0 = rm.addr.load(std::memory_order_relaxed);
      uint64_t m1 = rm.end.load(std::memory_order_relaxed);
      if (m1 <= u0 || m0 >= u1) continue;
      if (st == 2) {
        if (wait_remote_slot(rm) && waited_slot != i) {
          waited_slot = i;
          --i;
        }
        continue;
      }
      uint32_t exp = 1;
      if (!rm.state.compare_exchange_strong(exp, 2, std::memory_order_acq_rel)) {
        if (exp == 2 && wait_remote_slot(rm) && waited_slot != i) {
          waited_slot = i;
          --i;
        }
        continue;
      }
      m0 = rm.addr.load(std::memory_order_relaxed);
      m1 = rm.end.load(std::memory_order_relaxed);
      if (rm.target_task.load(std::memory_order_relaxed) != self_task || m1 <= u0 || m0 >= u1) {
        rm.state.store(1, std::memory_order_release);
        continue;
      }
      int32_t eid = rm.entry_id;
      uint64_t offset = rm.offset;
      int32_t prot = rm.prot;
      bool imm = rm.immutable;
      if (u0 <= m0 && u1 >= m1) {
        rm.state.store(0, std::memory_order_release);
        port_gone(static_cast<uint64_t>(eid));
      } else if (u0 <= m0) {
        rm.addr.store(u1, std::memory_order_relaxed);
        rm.offset = offset + (u1 - m0);
        rm.state.store(1, std::memory_order_release);
      } else if (u1 >= m1) {
        rm.end.store(u0, std::memory_order_relaxed);
        rm.state.store(1, std::memory_order_release);
      } else {
        if (publish_split_remote(self_task, eid, prot, u1, m1 - u1, offset + (u1 - m0), imm)) {
          rm.end.store(u0, std::memory_order_relaxed);
          rm.state.store(1, std::memory_order_release);
        } else {
          if (realize_remote_map(eid, m0, m1 - m0, offset, prot, imm) && prot != PROT_NONE)
            record_completed_mapping(m0, m1, PROT_READ);
          rm.state.store(0, std::memory_order_release);
          port_gone(static_cast<uint64_t>(eid));
        }
      }
    }
  }
  invalidate_completed_mapping(u0, u1);
  if (g_local_count.load(std::memory_order_relaxed) == 0) return;
  LocalGuard lg;
  remove_overlap_locked(u0, u1);
}

void on_protect(uint64_t addr, uint64_t len, int new_prot) {
  if (!len) return;
  gpu::on_protect(addr, len, new_prot);
  vm::note_cache_data_change(addr, len);
  bump_maps_gen();
  g_regions.forget(addr, addr + len);
  g_fresh.forget(addr, addr + len);
  if (new_prot != (PROT_READ | PROT_EXEC)) isa_compat::forget(addr, len);
  if (!(new_prot & PROT_READ) || !(new_prot & PROT_WRITE))
    invalidate_completed_mapping(addr, addr + len, new_prot);
  if (g_local_count.load(std::memory_order_relaxed) == 0) return;
  uint64_t lo = addr, hi = addr + len;
  LocalGuard lg;
  if ((new_prot & PROT_WRITE) || !(new_prot & PROT_READ)) {
    remove_overlap_locked(lo, hi);
    return;
  }
  for (int i = g_local_used - 1; i >= 0; --i) {
    if (i >= g_local_used) continue;
    LocalMap& m = g_local[i];
    if (m.hi <= lo || m.lo >= hi) continue;
    if (lo <= m.lo && hi >= m.hi) {
      m.orig_prot = new_prot;
    } else {
      LocalMap orig = m;
      erase_slot_locked(i);
      if (orig.lo < lo) {
        LocalMap left = orig;
        left.hi = lo;
        if (!insert_slot_locked(left) && left.cow_ro && (left.orig_prot & PROT_WRITE))
          mprotect(reinterpret_cast<void*>(left.lo), left.hi - left.lo, left.orig_prot);
      }
      LocalMap mid = orig;
      mid.lo = std::max(orig.lo, lo);
      mid.hi = std::min(orig.hi, hi);
      mid.file_off += (mid.lo - orig.lo);
      mid.orig_prot = new_prot;
      insert_slot_locked(mid);
      if (hi < orig.hi) {
        LocalMap right = orig;
        right.lo = hi;
        right.file_off += (hi - orig.lo);
        if (!insert_slot_locked(right) && right.cow_ro && (right.orig_prot & PROT_WRITE))
          mprotect(reinterpret_cast<void*>(right.lo), right.hi - right.lo, right.orig_prot);
      }
    }
  }
}

void reset_local() {
  bump_maps_gen();
  isa_compat::forget_all();
  g_regions.reset(false);
  g_fresh.reset(false);
  g_copy_busy.clear(std::memory_order_relaxed);
  new (&g_local_lock) Lock();
  g_local_used = 0;
  g_local_count.store(0, std::memory_order_relaxed);
  g_cow_count.store(0, std::memory_order_relaxed);
  new (&g_completed_lock) Lock();
  memset(g_completed, 0, sizeof g_completed);
  g_completed_next = 0;
  g_completed_gen = 0;
  g_completed_count.store(0, std::memory_order_relaxed);
}

void reset_lock_after_fork() {
  isa_compat::reset_after_fork();
  g_regions.reset(true);
  g_fresh.reset(true);
  g_copy_busy.clear(std::memory_order_relaxed);
  new (&g_local_lock) Lock();
  new (&g_completed_lock) Lock();
  memset(g_completed, 0, sizeof g_completed);
  g_completed_next = 0;
  g_completed_gen = 0;
  g_completed_count.store(0, std::memory_order_relaxed);
}

int logical_prot(uint64_t addr, int host_prot) {
  if (!(host_prot & PROT_WRITE) && gpu::is_watched_writable(addr, addr + 1))
    host_prot |= PROT_WRITE;
  if (g_cow_count.load(std::memory_order_relaxed) == 0) return host_prot;
  LocalGuard lg;
  for (int i = 0; i < g_local_used; ++i) {
    const LocalMap& m = g_local[i];
    if (m.cow_ro && addr >= m.lo && addr < m.hi) return m.orig_prot;
  }
  return host_prot;
}

bool uniform_logical_prot(uint64_t lo, uint64_t hi, int host_prot, int* out_prot) {
  if (!(host_prot & PROT_WRITE) && gpu::is_watched_writable(lo, hi)) host_prot |= PROT_WRITE;
  if (g_cow_count.load(std::memory_order_relaxed) == 0) {
    *out_prot = host_prot;
    return true;
  }
  LocalGuard lg;
  bool seen_cow = false;
  int prot = host_prot;
  for (int i = 0; i < g_local_used; ++i) {
    const LocalMap& m = g_local[i];
    if (!m.cow_ro || m.hi <= lo || m.lo >= hi) continue;
    if (m.lo <= lo && hi <= m.hi) {
      *out_prot = m.orig_prot;
      return true;
    }
    if (!seen_cow) {
      prot = m.orig_prot;
      seen_cow = true;
    } else if (m.orig_prot != prot) {
      return false;
    }
  }
  if (seen_cow && prot != host_prot) return false;
  *out_prot = host_prot;
  return true;
}

uint64_t first_protected(uint64_t addr, uint64_t len) {
  const uint64_t hi = addr + len;
  return hi <= addr ? hi : unwritten_copy(addr, gpu::first_protected(addr, hi));
}

uint32_t ranges_to_search() {
  return g_cow_count.load(std::memory_order_relaxed) ? g_local_count.load(std::memory_order_relaxed) : 0;
}

int zero(uint64_t addr, uint64_t size) {
  constexpr uint64_t kStep = 256 * vm::kPage;
  const uint64_t end = addr + size;
  for (uint64_t at = addr; at < end;) {
    const uint64_t stop = std::min(end, at + kStep);
    const uint64_t copy = unwritten_copy(at, stop);
    uint64_t good = at;
    while (good < copy && can_store(good)) good += vm::kPage;
    if (good > at && (madvise(reinterpret_cast<void*>(at), good - at, MADV_FREE) != 0 ||
                      madvise(reinterpret_cast<void*>(at), good - at, MADV_DONTNEED) != 0))
      if (int kr = zero_mappings(at, good)) return kr;
    if (good < stop) return good == copy ? kKernNoAccess : zero_refused_at(good);
    at = good;
  }
  return 0;
}

int vm_copy(uint64_t src, uint64_t size, uint64_t dst) {
  if (!size) return 0;
  if (!vm::range_in_guest(src, size) || !vm::range_in_guest(dst, size)) return kKernInvalidAddress;

  if (size < kCowMinSize || ((src | dst | size) & (vm::kPage - 1)) ||
      (src < dst + size && dst < src + size))
    return copy_bytes(src, size, dst, false);

  gpu::prepare_write(dst, size);

  CopyTarget target;
  int dst_prot;
  if (int kr = classify_copy_target(dst, size, &target, &dst_prot); kr) return kr;
  if (target == CopyTarget::kBytes) return copy_bytes(src, size, dst, true);
  const int snap_prot = dst_prot & ~PROT_WRITE;

  ensure_table();

  SnapshotBacking sm;
  if (find_local_snapshot(src, size, &sm)) {
    int fd = fd_for(sm.entry_id, true);
    if (fd >= 0) {
      uint64_t foff = sm.file_off;
      bool mapped_ok = false;
      {
        LocalGuard lg;
        remove_overlap_locked(dst, dst + size);
        LocalMap dm{dst, dst + size, sm.entry_id, foff, dst_prot, true, false, true};
        if (insert_slot_locked(dm)) {
          vm::note_ro_cache_write(dst, size);
          void* r = mmap(reinterpret_cast<void*>(dst), size, snap_prot, MAP_PRIVATE | MAP_FIXED,
                         fd, static_cast<off_t>(foff));
          if (r != MAP_FAILED) {
            mapped_ok = true;
          } else {
            remove_overlap_locked(dst, dst + size);
          }
        }
      }
      close(fd);
      if (mapped_ok) {
        bump_maps_gen();
        ILOG(kVm, "vm_copy zero-copy %#llx+%#llx -> %#llx (entry %d)",
             (unsigned long long)src, (unsigned long long)size, (unsigned long long)dst, sm.entry_id);
        return 0;
      }
    }
  }

  MapInfo mi;
  if (map_info(src, &mi) && mi.lo <= src && src + size <= mi.hi) {
    int src_prot = mi.prot;
    const bool uniform_src = uniform_logical_prot(src, src + size, mi.prot, &src_prot);
    const bool readable = uniform_src ? ((src_prot & PROT_READ) != 0) : ((mi.prot & PROT_READ) != 0);
    if (readable) {
      int idx = -1;
      int fd = new_backing(size, &idx, true);
      if (fd >= 0) {
        bool guarded = uniform_src && !mi.shared && begin_cow_guard(src, size, src_prot);
        void* tmp = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (tmp != MAP_FAILED) {
          if (!guarded || !copy_sparse_snapshot(tmp, src, size, idx, mi))
            safe_copy_from_guest(tmp, src, size, idx);
          munmap(tmp, size);

          bool src_mapped = guarded && commit_cow_guard(src, size, idx, fd, src_prot);

          bool dst_ok = false;
          {
            LocalGuard lg;
            remove_overlap_locked(dst, dst + size);
            LocalMap dm{dst, dst + size, idx, 0, dst_prot, true, false, true};
            if (insert_slot_locked(dm)) {
              vm::note_ro_cache_write(dst, size);
              void* r = mmap(reinterpret_cast<void*>(dst), size, snap_prot, MAP_PRIVATE | MAP_FIXED, fd, 0);
              if (r != MAP_FAILED) {
                dst_ok = true;
              } else {
                remove_overlap_locked(dst, dst + size);
              }
            }
          }
          close(fd);
          if (src_mapped || dst_ok) {
            port_gone(static_cast<uint64_t>(idx));
          } else {
            discard_new_entry(idx);
          }
          if (dst_ok) {
            bump_maps_gen();
            ILOG(kVm, "vm_copy snapshot %#llx+%#llx -> %#llx (new entry %d)",
                 (unsigned long long)src, (unsigned long long)size, (unsigned long long)dst, idx);
            return 0;
          }
        } else {
          if (guarded) abort_cow_guard(src, size);
          close(fd);
          discard_new_entry(idx);
        }
      }
    }
  }

  return copy_bytes(src, size, dst, true);
}

int make_entry(uint64_t* size, uint64_t offset, uint32_t permission, uint32_t parent, uint32_t* name) {
  ensure_table();
  uint64_t len = vm::round_up(*size);
  if (!len) return 4;
  int prot = static_cast<int>(permission & 7);
  if (parent) {
    uint64_t pdata = 0;
    if (ipc::kobject_of(parent, &pdata) != mig::Kobj::kMemEntry) return 4;
    if (permission & 0x40 ) prot &= entry_prot(pdata);
    if (prot & ~entry_prot(pdata)) return 2;
    int idx = new_view(static_cast<int>(entry_index(pdata)), vm::round_down(offset), len, -1);
    if (idx < 0) return 4;
    *size = len;
    *name = port_for(idx, prot);
    return 0;
  }

  const bool named_create = (permission & 0x020000 ) != 0;
  const bool want_copy = (permission & 0x200000 ) != 0;
  uint64_t addr = 0;

  struct ShareSlice {
    uint64_t lo;
    uint64_t hi;
    int prot;
  };
  std::vector<ShareSlice> slices;
  bool any_exec_slice = false;
  bool need_exec_rw = false;

  if (!named_create) {
    addr = vm::round_down(offset);
    if (!vm::range_in_guest(addr, len)) return 1;

    if (want_copy) {
      SnapshotBacking lm;
      if (find_local_snapshot(addr, len, &lm)) {
        int idx = new_view(lm.entry_id, lm.file_off, len, 1);
        if (idx > 0) {
          *size = len;
          *name = port_for(idx, prot);
          ILOG(kVm, "memory entry from %#llx: zero-copy shares immutable entry %d (+%#llx) as %d",
               (unsigned long long)offset, lm.entry_id, (unsigned long long)lm.file_off, idx);
          return 0;
        }
      }
    } else {
      LocalMap lm;
      if (find_local_covering(addr, len, &lm) && lm.shared && !lm.immutable) {
        uint64_t sub_off = lm.file_off + (addr - lm.lo);
        int idx = new_view(lm.entry_id, sub_off, len, 0);
        if (idx > 0) {
          *size = len;
          *name = port_for(idx, prot);
          ILOG(kVm, "memory entry from %#llx: shares entry %d (+%#llx) as %d",
               (unsigned long long)offset, lm.entry_id, (unsigned long long)sub_off, idx);
          return 0;
        }
      }
    }

    bool fresh = false;
    if (!want_copy) {
      uint64_t flo = 0, fhi = 0;
      if (g_fresh.find(addr, &flo, &fhi) && addr + len <= fhi) {
        fresh = true;
        if (g_local_count.load(std::memory_order_relaxed)) {
          LocalGuard lg;
          for (int i = 0; i < g_local_used && fresh; ++i)
            if (g_local[i].lo < addr + len && g_local[i].hi > addr) fresh = false;
        }
      }
      if (fresh) {
        prepare_write(addr, len);
        slices.push_back({addr, addr + len, PROT_READ | PROT_WRITE});
      }
    }

    if (!want_copy && !fresh) {
      prepare_write(addr, len);
      uint64_t cursor = addr;
      const uint64_t end = addr + len;
      bool covered = true;
      bool shared_ok = true;
      int shared_id = -1;
      uint64_t base_off = 0;
      visit_maps(addr, [&](uint64_t lo, uint64_t hi, uint64_t off, int host_prot, bool shared,
                           const char* p) {
        if (lo > cursor) {
          covered = false;
          shared_ok = false;
          return false;
        }
        if (hi <= cursor) return true;
        const uint64_t s_hi = std::min(hi, end);
        if (shared_ok) {
          const char* m = shared ? strstr(p, "/.ikernel-shm/mem-") : nullptr;
          if (!m || strstr(m, "(deleted)")) {
            shared_ok = false;
          } else {
            const int id = atoi(m + strlen("/.ikernel-shm/mem-"));
            const uint64_t slice_off = off + (cursor - lo);
            if (id <= 0) {
              shared_ok = false;
            } else if (shared_id < 0) {
              shared_id = id;
              base_off = slice_off;
            } else if (id != shared_id || slice_off != base_off + (cursor - addr)) {
              shared_ok = false;
            }
          }
        }
        if (host_prot == PROT_NONE) {
          for (uint64_t pg = cursor; pg < s_hi; pg += vm::kPage) {
            if (vm::is_free(pg, vm::kPage)) {
              covered = false;
              shared_ok = false;
              return false;
            }
          }
        }
        const int vprot = logical_prot(cursor, host_prot);
        const bool is_exec = (vprot & PROT_EXEC) != 0;
        const int sprot = is_exec ? (vprot | PROT_READ) : (PROT_READ | PROT_WRITE);
        if (is_exec) {
          any_exec_slice = true;
          if (sprot & PROT_WRITE) need_exec_rw = true;
        }
        if (!slices.empty() && slices.back().hi == cursor && slices.back().prot == sprot) {
          slices.back().hi = s_hi;
        } else {
          slices.push_back({cursor, s_hi, sprot});
        }
        cursor = s_hi;
        return cursor < end;
      });
      if (shared_ok && cursor >= end && shared_id > 0) {
        int idx = new_view(shared_id, base_off, len, 0);
        if (idx > 0) {
          *size = len;
          *name = port_for(idx, prot);
          ILOG(kVm, "memory entry from %#llx: shares mapped entry %d (+%#llx) as %d",
               (unsigned long long)offset, shared_id, (unsigned long long)base_off, idx);
          return 0;
        }
      }
      if (!covered || cursor < end || slices.empty()) return 1;
    }
  }

  int idx = -1;
  const Ledger ledger = !named_create                    ? Ledger::kNone
                        : (permission & 0x040000 ) ? Ledger::kPurgeable
                        : (permission & 0x002000 ) ? Ledger::kTagged
                                                                    : Ledger::kNone;
  int fd = new_backing(len, &idx, !named_create && want_copy, ledger);
  if (fd < 0) return 6;

  if (!named_create) {
    if (!want_copy && any_exec_slice) {
      bool allow_exec_rw = false;
      if (need_exec_rw) {
        void* p = mmap(nullptr, vm::kPage, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_SHARED, fd, 0);
        if (p != MAP_FAILED) {
          munmap(p, vm::kPage);
          allow_exec_rw = true;
        }
      }
      bool allow_exec_rx = allow_exec_rw;
      int probe_err = 0;
      if (!allow_exec_rx) {
        void* p = mmap(nullptr, vm::kPage, PROT_READ | PROT_EXEC, MAP_SHARED, fd, 0);
        if (p != MAP_FAILED) {
          munmap(p, vm::kPage);
          allow_exec_rx = true;
        } else {
          probe_err = errno;
        }
      }
      if (!allow_exec_rx) {
        close(fd);
        discard_new_entry(idx);
        return exec_denied(probe_err) ? 2 : 1;
      }
      if (!allow_exec_rw) {
        for (auto& s : slices) {
          if (s.prot & PROT_EXEC) s.prot &= ~PROT_WRITE;
        }
      }
    }

    bool guarded = false;
    int orig_prot = PROT_READ | PROT_WRITE;
    MapInfo src_mi{};
    if (want_copy && len >= kCowMinSize) {
      if (map_info(addr, &src_mi) && src_mi.lo <= addr) {
        orig_prot = src_mi.prot;
        if (!(src_mi.prot & PROT_EXEC) && addr + len <= src_mi.hi &&
            !src_mi.shared && (src_mi.prot & PROT_READ)) {
          guarded = begin_cow_guard(addr, len, orig_prot);
        }
      }
    }

    void* tmp = mmap(nullptr, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (tmp == MAP_FAILED) {
      if (guarded) abort_cow_guard(addr, len);
      close(fd);
      discard_new_entry(idx);
      return 6;
    }
    int kr = 0;
    if (want_copy) {
      if (!guarded || !copy_sparse_snapshot(tmp, addr, len, idx, src_mi))
        kr = stage_source(tmp, addr, len);
    } else {
      safe_copy_from_guest(tmp, addr, len, idx);
    }
    munmap(tmp, len);
    if (kr) {
      if (guarded) abort_cow_guard(addr, len);
      close(fd);
      shm::Hold h(g->lock);
      free_entry(idx);
      return kr;
    }

    if (want_copy) {
      if (guarded) commit_cow_guard(addr, len, idx, fd, orig_prot);
    } else {
      int map_error = 0;
      bool mapped_any = false;
      {
        LocalGuard lg;
        vm::note_ro_cache_write(addr, len);
        remove_overlap_locked(addr, addr + len);
        for (const auto& s : slices) {
          void* sr = mmap(reinterpret_cast<void*>(s.lo), s.hi - s.lo, s.prot,
                          MAP_SHARED | MAP_FIXED, fd, static_cast<off_t>(s.lo - addr));
          if (sr == MAP_FAILED) {
            map_error = errno;
            break;
          }
          mapped_any = true;
          if (s.prot & PROT_EXEC) {
            clear_code_cache(s.lo, s.hi - s.lo);
          }
        }
        if (!map_error) {
          for (const auto& s : slices) {
            insert_slot_locked({s.lo, s.hi, idx, s.lo - addr, s.prot, false, true, false});
          }
        }
        bump_maps_gen();
      }
      if (map_error) {
        close(fd);
        if (mapped_any) {
          port_gone(static_cast<uint64_t>(idx));
        } else {
          discard_new_entry(idx);
        }
        return exec_denied(map_error) ? 2 : 1;
      }
    }
  }

  close(fd);
  *size = len;
  *name = port_for(idx, prot);
  ILOG(kVm, "memory entry %d: %#llx bytes (flags %#x) from %#llx", idx, (unsigned long long)len, permission,
       (unsigned long long)offset);
  return 0;
}

Ledger ledger_of(uint64_t data) {
  const uint64_t index = entry_index(data);
  ensure_table();
  shm::Hold h(g->lock);
  if (index == 0 || index >= kEntries || !g->entries[index].used) return Ledger::kNone;
  return g->entries[index].ledger;
}

int map_entry(uint64_t index, uint64_t* addr_io, uint64_t size, uint64_t mask, uint32_t flags,
              uint64_t offset, bool copy, int cur_prot) {
  ensure_table();
  EntrySnapshot e{};
  int file_id = static_cast<int>(index);
  uint64_t backing_size = 0;
  struct FilePin {
    int id = 0;
    void release() {
      if (id > 0) {
        drop_ref(id);
        id = 0;
      }
    }
    ~FilePin() { release(); }
  } file_pin;
  {
    shm::Hold h(g->lock);
    if (index == 0 || index >= kEntries) return 4;
    e = snapshot_entry_locked(static_cast<int>(index));
    if (e.used) {
      if (e.backing > 0) {
        file_id = e.backing;
        if (file_id >= kEntries || !g->entries[file_id].used) return 4;
      }
      backing_size = g->entries[file_id].file_size.load(std::memory_order_relaxed);
      add_ref_locked(file_id);
      file_pin.id = file_id;
    }
  }
  if (!e.used) return 4;
  if (size > UINT64_MAX - (vm::kPage - 1)) return 4;
  if (!size) size = e.size > offset ? e.size - offset : 0;
  uint64_t len = vm::round_up(size);
  if (!len) return 4;
  if (e.backing > 0) {
    if (offset > e.size || len > e.size - offset || e.base > UINT64_MAX - offset) return 4;
  } else if (offset > UINT64_MAX - len) {
    return 4;
  }

  const uint64_t file_off = e.base + offset;
  const bool use_private = copy || e.immutable;
  const bool need_grow = e.backing == 0 && file_off + len > backing_size;
  int fd = fd_for(file_id, use_private && !need_grow);
  if (fd < 0) return 4;
  if (need_grow && !grow_backing_file(fd, file_id, file_off + len)) {
    close(fd);
    return kKernResourceShortage;
  }
  int prot = (cur_prot & kExactProt) ? (cur_prot & 7) : (cur_prot ? cur_prot : PROT_READ);
  bool snapshot = copy && !e.immutable;
  if (!snapshot && (prot & PROT_EXEC) && (flags & 0x4000)) {
    int kr = probe_exec(fd, prot, use_private);
    if (kr && (!use_private || kr != kKernProtectionFailure)) {
      close(fd);
      return kr;
    }
    snapshot = kr != 0;
  }
  if (snapshot) {
    struct SnapshotRequest {
      int fd;
      uint64_t len;
      uint64_t offset;
      int prot;
    } req{fd, len, file_off, prot};
    int kr = vm::map_prepared(addr_io, len, mask, flags, prot,
        +[](void* context, void** staged) {
          auto& r = *static_cast<SnapshotRequest*>(context);
          return stage_private_from_fd(r.fd, r.len, r.offset, r.prot, staged);
        }, &req);
    close(fd);
    if (!kr && (prot & PROT_EXEC))
      __builtin___clear_cache(reinterpret_cast<char*>(*addr_io), reinterpret_cast<char*>(*addr_io + len));
    return kr;
  }
  uint64_t addr = *addr_io;
  int kr = vm::map_anon(&addr, len, mask, flags, PROT_NONE);
  if (kr) { close(fd); return kr; }

  if (copy && !e.immutable && (prot & PROT_EXEC)) {
    bool ok = map_private_from_fd(fd, addr, len, file_off, prot);
    close(fd);
    if (!ok) {
      vm::release(addr, len);
      return 2;
    }
    *addr_io = addr;
    return 0;
  }
  bool track_cow = e.immutable && len >= kCowMinSize && (prot & PROT_READ);
  int map_prot = track_cow ? (prot & ~PROT_WRITE) : prot;
  void* r = MAP_FAILED;
  int err = 0;
  {
    LocalGuard lg;
    remove_overlap_locked(addr, addr + len);
    bool tracked = false;
    if (track_cow) {
      tracked = insert_slot_locked({addr, addr + len, file_id, file_off, prot, true, false, true});
      if (!tracked) map_prot = prot;
    }
    r = mmap(reinterpret_cast<void*>(addr), len, map_prot,
             (use_private ? MAP_PRIVATE : MAP_SHARED) | MAP_FIXED, fd, static_cast<off_t>(file_off));
    if (r == MAP_FAILED) {
      err = errno;
      if (tracked) remove_overlap_locked(addr, addr + len);
    } else if (!tracked) {
      if (!use_private) {
        insert_slot_locked({addr, addr + len, file_id, file_off, prot, false, true, false});
      } else if (e.immutable && !(prot & PROT_WRITE)) {
        insert_slot_locked({addr, addr + len, file_id, file_off, prot, true, false, true});
      }
    }
  }
  if (r == MAP_FAILED) {
    if (use_private && (prot & PROT_EXEC) && exec_denied(err)) {
      bool ok = map_private_from_fd(fd, addr, len, file_off, prot);
      close(fd);
      if (!ok) {
        vm::release(addr, len);
        return 2;
      }
      *addr_io = addr;
      ILOG(kVm, "map private exec memory entry %llu (file %d+%#llx) at %#llx+%#llx",
           (unsigned long long)index, file_id, (unsigned long long)file_off,
           (unsigned long long)addr, (unsigned long long)len);
      return 0;
    }
    close(fd);
    vm::release(addr, len);
    return (!use_private && (prot & PROT_EXEC) && exec_denied(err)) ? 2 : 3;
  }
  close(fd);
  if (prot & PROT_EXEC)
    clear_code_cache(addr, len);
  bump_maps_gen(addr, addr + len);
  *addr_io = addr;
  ILOG(kVm, "map memory entry %llu (file %d+%#llx) at %#llx+%#llx", (unsigned long long)index, file_id,
       (unsigned long long)file_off, (unsigned long long)addr, (unsigned long long)len);
  return 0;
}

namespace {

bool make_exportable(uint64_t addr, uint64_t len, int prot) {
  for (int attempt = 0; ; ++attempt) {
    int idx = 0;
    int fd = new_backing(len, &idx, false, Ledger::kNone, true);
    bool ok = fd >= 0 && vm::make_shareable(addr, len, prot, fd);
    int err = errno;
    if (fd >= 0) close(fd);
    if (ok) {
      port_gone(idx);
      return true;
    }
    if (fd >= 0) {
      shm::Hold h(g->lock);
      free_entry(idx);
    }
    if (attempt || (err != ENOSPC && err != EDQUOT)) return false;
    reclaim_dead_remote();
    collect_unlocked();
  }
}

bool share_range(uint64_t start, uint64_t len, uint64_t dst, const MapInfo* first_mi) {
  for (uint64_t p = start; p < start + len;) {
    MapInfo mi;
    if (p == start && first_mi) {
      mi = *first_mi;
    } else if (!map_info(p, &mi)) {
      return false;
    }
    const uint64_t n = (mi.hi < start + len ? mi.hi : start + len) - p;
    if (!mi.shared) {
      const bool anonymous = mi.path[0] == 0 || mi.path[0] == '[';
      if (!anonymous || (mi.prot & PROT_EXEC)) return false;
      if (!make_exportable(p, n, mi.prot) && !vm::make_shareable(p, n, mi.prot)) return false;
    }
    if (!vm::share_at(p, n, dst + (p - start))) return false;
    p += n;
  }
  return true;
}

int stage_remap(uint64_t* addr, uint64_t len, uint64_t mask, uint32_t flags,
                uint64_t start, bool copy, const MapInfo& mi, int dst_prot) {
  void* tmp = mmap(nullptr, len, copy ? PROT_READ | PROT_WRITE : PROT_NONE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (tmp == MAP_FAILED) return kKernResourceShortage;
  int kr = 0;
  if (copy) {
    kr = stage_source(tmp, start, len);
    if (!kr && (dst_prot & PROT_EXEC))
      __builtin___clear_cache(static_cast<char*>(tmp), static_cast<char*>(tmp) + len);
    if (!kr && mprotect(tmp, len, dst_prot) != 0) kr = kKernProtectionFailure;
  } else {
    if (start + len > mi.hi || !share_range(start, len, reinterpret_cast<uint64_t>(tmp), &mi))
      kr = kKernInvalidAddress;
    if (!kr && mprotect(tmp, len, dst_prot) != 0) kr = kKernProtectionFailure;
  }
  if (!kr) return install_staged(addr, len, mask, flags, dst_prot, tmp);
  munmap(tmp, len);
  return kr;
}

int validate_remap_range_and_prot(uint64_t size, uint64_t src, bool copy, bool prot_inout,
                                  const int* cur, const int* max, uint64_t* start_out,
                                  uint64_t* len_out, uint64_t* off_out, int* req_cur_out,
                                  int* req_max_out) {
  uint64_t off_in_page = src & (vm::kPage - 1);
  if (size == 0) return 4;
  if (size > UINT64_MAX - off_in_page - (vm::kPage - 1)) return 1;
  uint64_t start = vm::round_down(src);
  uint64_t len = vm::round_up(size + off_in_page);
  if (!vm::range_in_guest(start, len)) return 1;
  int req_cur = 0, req_max = 0;
  if (prot_inout) {
    req_cur = *cur;
    req_max = *max;
    if ((req_cur & ~7) || (req_max & ~7) || (req_cur & ~req_max)) return 4;
    if ((req_max & (PROT_WRITE | PROT_EXEC)) == (PROT_WRITE | PROT_EXEC)) return 2;
    const uint64_t end = start + len;
    for (uint64_t p = start; p < end;) {
      MapInfo seg;
      if (!map_info(p, &seg)) return 1;
      const uint64_t seg_end = std::min(seg.hi, end);
      if (seg.prot == PROT_NONE) {
        for (uint64_t pg = p; pg < seg_end; pg += vm::kPage) {
          if (vm::is_free(pg, vm::kPage)) return 1;
        }
      }
      int uprot = 0;
      if (uniform_logical_prot(p, seg_end, seg.prot, &uprot)) {
        if (copy ? !(uprot & PROT_READ) : (uprot & req_cur) != req_cur) return 2;
      } else {
        for (uint64_t pg = p; pg < seg_end; pg += vm::kPage) {
          const int pprot = logical_prot(pg, seg.prot);
          if (copy ? !(pprot & PROT_READ) : (pprot & req_cur) != req_cur) return 2;
        }
      }
      p = seg_end;
    }
  }
  *start_out = start;
  *len_out = len;
  *off_out = off_in_page;
  *req_cur_out = req_cur;
  *req_max_out = req_max;
  return 0;
}

}

int remap(uint64_t* addr_io, uint64_t size, uint64_t mask, uint32_t flags, uint64_t src, bool copy,
          int* cur, int* max, bool prot_inout) {
  uint64_t start = 0, len = 0, off_in_page = 0;
  int req_cur = 0, req_max = 0;
  if (int kr = validate_remap_range_and_prot(size, src, copy, prot_inout, cur, max, &start, &len,
                                             &off_in_page, &req_cur, &req_max))
    return kr;
  if (!copy) prepare_write(start, len);
  MapInfo mi;
  if (!map_info(start, &mi)) return 1;
  mi.prot = logical_prot(start, mi.prot);
  const int dst_prot = prot_inout ? req_cur : mi.prot;
  uint64_t addr = *addr_io;
  const bool whole = start + len <= mi.hi;
  const bool overlap = !(flags & 1) && (flags & 0x4000) &&
                       vm::range_in_guest(addr, len) && addr < start + len && start < addr + len;
  const bool reuse_file = whole && !mi.shared && mi.path[0] == '/' &&
                          (mi.prot & PROT_READ) && !(mi.prot & PROT_WRITE);
  if (overlap || (copy && !reuse_file)) {
    int kr = stage_remap(&addr, len, mask, flags, start, copy, mi, dst_prot);
    if (kr) return kr;
    *addr_io = addr + off_in_page;
    *cur = dst_prot;
    *max = prot_inout ? req_max : 7;
    return 0;
  }
  int kr = vm::map_anon(&addr, len, mask, flags, PROT_NONE);
  if (kr) return kr;
  bool done = false;
  const bool shared = !copy && share_range(start, len, addr, &mi);
  if (shared) {
    if (prot_inout) {
      if (mprotect(reinterpret_cast<void*>(addr), len, dst_prot) != 0) {
        vm::release(addr, len);
        return 2;
      }
      bump_maps_gen(addr, addr + len);
    }
    done = true;
  } else if (whole && mi.path[0] == '/' && !(copy && mi.shared)) {
    int fd = open(mi.path, (dst_prot & PROT_WRITE) && mi.shared && !copy ? O_RDWR | O_CLOEXEC
                                                                       : O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
      int mf = (mi.shared && !copy ? MAP_SHARED : MAP_PRIVATE) | MAP_FIXED;
      int prot = dst_prot;
      const bool need_write_copy = !mi.shared && (mi.prot & PROT_WRITE);
      if (need_write_copy) prot |= PROT_WRITE;
      void* r = mmap(reinterpret_cast<void*>(addr), len, prot, mf, fd,
                     static_cast<off_t>(mi.offset + (start - mi.lo)));
      close(fd);
      done = r != MAP_FAILED;
      if (done && need_write_copy) {
        safe_copy_from_guest(reinterpret_cast<void*>(addr), start, len, -1);
        if ((prot & ~dst_prot) != 0 && mprotect(reinterpret_cast<void*>(addr), len, dst_prot) != 0)
          done = false;
      }
    }
  }
  if (!done) {
    if (!copy) ILOG(kMissing, "mach_vm_remap %#llx: shared remap of anonymous memory done as a copy",
                    (unsigned long long)src);
    if (mmap(reinterpret_cast<void*>(addr), len, PROT_READ | PROT_WRITE,
             MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED) {
      vm::release(addr, len);
      return 3;
    }
    safe_copy_from_guest(reinterpret_cast<void*>(addr), start, len, -1);
    if (mprotect(reinterpret_cast<void*>(addr), len, dst_prot) != 0) {
      vm::release(addr, len);
      return 2;
    }
  }
  if (dst_prot & PROT_EXEC)
    clear_code_cache(addr, len);
  if (!shared) bump_maps_gen();
  *addr_io = addr + off_in_page;
  *cur = dst_prot;
  *max = prot_inout ? req_max : 7;
  ILOG(kVm, "remap %#llx+%#llx -> %#llx (%s)", (unsigned long long)src, (unsigned long long)size,
       (unsigned long long)*addr_io, shared ? "the same pages" : done ? mi.path : "copy");
  return 0;
}

void task_gone(int task) {
  if (!g || task < 0) return;
  for (int i = 0; i < kRemoteMaps; ++i) {
    RemoteMap& rm = g->remote[i];
    if (rm.state.load(std::memory_order_acquire) != 1 ||
        rm.target_task.load(std::memory_order_relaxed) != task) continue;
    uint32_t exp = 1;
    if (rm.state.compare_exchange_strong(exp, 2, std::memory_order_acq_rel)) {
      if (rm.target_task.load(std::memory_order_relaxed) == task) {
        int32_t eid = rm.entry_id;
        rm.state.store(0, std::memory_order_release);
        port_gone(static_cast<uint64_t>(eid));
      } else {
        rm.state.store(1, std::memory_order_release);
      }
    }
  }
}

int map_entry_remote(int target_task, uint64_t index, uint64_t* addr_io, uint64_t size, uint64_t mask,
                     uint32_t flags, uint64_t offset, bool copy, int cur_prot) {
  ensure_table();
  if (ipc::pid_of_task(target_task) < 0) return 4;
  EntrySnapshot e{};
  int file_id = 0;
  uint64_t backing_size = 0;
  bool imm = false;
  {
    shm::Hold h(g->lock);
    if (index == 0 || index >= kEntries || !g->entries[index].used) return 4;
    e = snapshot_entry_locked(static_cast<int>(index));
    file_id = e.backing > 0 ? e.backing : static_cast<int>(index);
    if (file_id <= 0 || file_id >= kEntries || !g->entries[file_id].used) return 4;
    add_ref_locked(file_id);
    backing_size = g->entries[file_id].file_size.load(std::memory_order_relaxed);
    imm = g->entries[file_id].immutable;
  }
  if (size > UINT64_MAX - (vm::kPage - 1)) {
    port_gone(static_cast<uint64_t>(file_id));
    return 4;
  }
  if (!size) size = e.size > offset ? e.size - offset : 0;
  uint64_t len = vm::round_up(size);
  if (!len || (e.backing > 0 ? (offset > e.size || len > e.size - offset || e.base > UINT64_MAX - offset)
                             : (offset > UINT64_MAX - len))) {
    port_gone(static_cast<uint64_t>(file_id));
    return 4;
  }
  if (len > kRemoteHi - kRemoteLo) {
    port_gone(file_id);
    return 3;
  }
  const int eff_prot = (cur_prot & kExactProt) ? (cur_prot & 7) : cur_prot ? (cur_prot & 7) : (PROT_READ | PROT_WRITE);
  if (!copy && !imm && (eff_prot & PROT_EXEC)) {
    int pfd = fd_for(file_id, !(eff_prot & PROT_WRITE));
    if (pfd < 0) {
      port_gone(static_cast<uint64_t>(file_id));
      return 4;
    }
    int kr = probe_exec(pfd, eff_prot, false);
    close(pfd);
    if (kr) {
      port_gone(static_cast<uint64_t>(file_id));
      return kr;
    }
  }
  uint64_t file_off = e.base + offset;
  if (e.backing == 0 && file_off + len > backing_size) {
    int fd = fd_for(file_id, false);
    bool ok = fd >= 0 && grow_backing_file(fd, file_id, file_off + len);
    if (fd >= 0) close(fd);
    if (!ok) {
      port_gone(file_id);
      return kKernResourceShortage;
    }
  }
  if (copy && !imm) {
    int snapshot = snapshot_entry(file_id, file_off, len);
    port_gone(file_id);
    if (snapshot < 0) return kKernResourceShortage;
    file_id = snapshot;
    file_off = 0;
    imm = true;
  }
  uint64_t align = vm::kPage;
  if (mask && (mask & (mask + 1)) == 0 && mask + 1 > align) align = mask + 1;
  uint64_t addr = 0;
  int slot = -1;
  for (int pass = 0; pass < 2 && slot < 0; ++pass) {
    if (pass == 1) reclaim_dead_remote();
    shm::Hold h(g->lock);
    int start_idx = g->remote_hint % kRemoteMaps;
    if (start_idx < 0) start_idx = 0;
    for (int j = 0; j < kRemoteMaps; ++j) {
      int cand = (start_idx + j) % kRemoteMaps;
      if (g->remote[cand].state.load(std::memory_order_acquire) == 0) {
        slot = cand;
        g->remote_hint = (cand + 1) % kRemoteMaps;
        break;
      }
    }
    if (slot < 0) continue;
    if (g->remote_cursor < kRemoteLo || g->remote_cursor >= kRemoteHi) g->remote_cursor = kRemoteLo;
    uint64_t cur = (g->remote_cursor + align - 1) & ~(align - 1);
    if (cur + len > kRemoteHi) cur = kRemoteLo;
    addr = cur;
    g->remote_cursor = cur + len;
    RemoteMap& rm = g->remote[slot];
    rm.state.store(3, std::memory_order_relaxed);
    rm.target_task.store(target_task, std::memory_order_relaxed);
    rm.entry_id = file_id;
    rm.prot = eff_prot;
    rm.addr.store(addr, std::memory_order_relaxed);
    rm.end.store(addr + len, std::memory_order_relaxed);
    rm.offset = file_off;
    rm.immutable = imm;
    rm.state.store(1, std::memory_order_release);
  }
  if (slot < 0) {
    port_gone(static_cast<uint64_t>(file_id));
    ILOG(kVm, "remote map entry %llu into task %d failed: pending table full",
         (unsigned long long)index, target_task);
    return 3;
  }
  if (ipc::pid_of_task(target_task) < 0) {
    task_gone(target_task);
    return 4;
  }
  (void)flags;
  *addr_io = addr;
  ILOG(kVm, "remote map entry %llu into task %d -> %#llx+%#llx prot %d copy %d",
       (unsigned long long)index, target_task, (unsigned long long)addr, (unsigned long long)len,
       cur_prot, copy ? 1 : 0);
  return 0;
}

int remap_remote(int target_task, uint64_t* addr_io, uint64_t size, uint64_t mask, uint32_t flags,
                 uint64_t src, bool copy, int* cur, int* max, bool prot_inout) {
  uint64_t start = 0, len = 0, off_in_page = 0;
  int req_cur = 0, req_max = 0;
  if (int kr = validate_remap_range_and_prot(size, src, copy, prot_inout, cur, max, &start, &len,
                                             &off_in_page, &req_cur, &req_max))
    return kr;
  if (!copy) prepare_write(start, len);
  MapInfo mi;
  if (!map_info(start, &mi)) return 1;
  int prot = logical_prot(start, mi.prot);
  int dst_prot = prot_inout ? req_cur : prot;
  uint64_t msz = len;
  uint32_t perm = static_cast<uint32_t>(prot & 7) | (copy ? 0x200000u  : 0u);
  uint32_t mport = 0;
  int kr = make_entry(&msz, start, perm, 0, &mport);
  if (kr) return kr;
  uint64_t idx = 0;
  if (ipc::kobject_of(mport, &idx) != mig::Kobj::kMemEntry) {
    ipc::port_deallocate(mport);
    return 4;
  }
  idx = entry_index(idx);
  uint64_t addr = *addr_io;
  kr = map_entry_remote(target_task, idx, &addr, len, mask, flags, 0, copy,
                        prot_inout ? (dst_prot | kExactProt) : dst_prot);
  ipc::port_deallocate(mport);
  if (kr) return kr;
  *addr_io = addr + off_in_page;
  *cur = dst_prot;
  *max = prot_inout ? req_max : 7;
  return 0;
}

bool remote_pending(uint64_t addr) {
  if (!g || addr < kRemoteLo || addr >= kRemoteHi) return false;
  int self_task = ipc::current_task();
  for (int i = 0; i < kRemoteMaps; ++i) {
    const RemoteMap& rm = g->remote[i];
    uint32_t st = rm.state.load(std::memory_order_acquire);
    if ((st == 1 || st == 2) && rm.target_task.load(std::memory_order_relaxed) == self_task &&
        addr >= rm.addr.load(std::memory_order_relaxed) && addr < rm.end.load(std::memory_order_relaxed))
      return true;
  }
  return false;
}

bool on_remote_fault(uint64_t fault_addr) {
  if (!g || fault_addr < kRemoteLo || fault_addr >= kRemoteHi) return false;
  int self_task = ipc::current_task();
  for (int pass = 0; pass < 2; ++pass) {
    bool waited = false;
    for (int i = 0; i < kRemoteMaps; ++i) {
      RemoteMap& rm = g->remote[i];
      uint32_t st = rm.state.load(std::memory_order_acquire);
      if (st != 1 && st != 2) continue;
      if (rm.target_task.load(std::memory_order_relaxed) != self_task) continue;
      uint64_t m0 = rm.addr.load(std::memory_order_relaxed);
      uint64_t m1 = rm.end.load(std::memory_order_relaxed);
      if (fault_addr < m0 || fault_addr >= m1) continue;
      if (st == 2) {
        if (!wait_remote_slot(rm)) return false;
        waited = true;
        break;
      }
      uint32_t exp = 1;
      if (!rm.state.compare_exchange_strong(exp, 2, std::memory_order_acq_rel)) {
        if (exp == 2) {
          if (!wait_remote_slot(rm)) return false;
          waited = true;
          break;
        }
        continue;
      }
      m0 = rm.addr.load(std::memory_order_relaxed);
      m1 = rm.end.load(std::memory_order_relaxed);
      if (rm.target_task.load(std::memory_order_relaxed) != self_task || fault_addr < m0 || fault_addr >= m1) {
        rm.state.store(1, std::memory_order_release);
        continue;
      }
      int32_t eid = rm.entry_id;
      uint64_t len = m1 - m0;
      uint64_t offset = rm.offset;
      int prot = rm.prot;
      bool ok = realize_remote_map(eid, m0, len, offset, prot, rm.immutable);
      if (ok && prot != PROT_NONE) record_completed_mapping(m0, m1, PROT_READ);
      rm.state.store(0, std::memory_order_release);
      port_gone(static_cast<uint64_t>(eid));
      return ok && prot != PROT_NONE;
    }
    if (!waited) break;
  }
  return retry_completed_mapping(fault_addr, PROT_READ);
}

}
