// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <atomic>
#include <cstdint>
#include <vector>

namespace idroid::memobj {

void init();
void start_collector();
void stop_collector();

inline uint64_t entry_index(uint64_t data) { return data & 0xffffffffu; }
inline int entry_prot(uint64_t data) { return 7 & ~static_cast<int>(data >> 32); }

int make_entry(uint64_t* size, uint64_t offset, uint32_t permission, uint32_t parent, uint32_t* name);

enum class Ledger : uint8_t { kNone, kTagged, kPurgeable };
Ledger ledger_of(uint64_t index);

void port_gone(uint64_t index);
void dead_counters(int32_t* entries, int64_t* bytes);
uint64_t backing_file_size(uint64_t index);

inline constexpr int kExactProt = 0x100;
int map_entry(uint64_t index, uint64_t* addr, uint64_t size, uint64_t mask, uint32_t flags,
              uint64_t offset, bool copy, int cur_prot);
int map_entry_remote(int target_task, uint64_t index, uint64_t* addr, uint64_t size, uint64_t mask,
                     uint32_t flags, uint64_t offset, bool copy, int cur_prot);
int remap_remote(int target_task, uint64_t* addr, uint64_t size, uint64_t mask, uint32_t flags,
                 uint64_t src, bool copy, int* cur, int* max, bool prot_inout = false);
bool on_remote_fault(uint64_t addr);
bool remote_pending(uint64_t addr);
void task_gone(int task);

int remap(uint64_t* addr, uint64_t size, uint64_t mask, uint32_t flags, uint64_t src, bool copy,
          int* cur, int* max, bool prot_inout = false);

int vm_copy(uint64_t src, uint64_t size, uint64_t dst);

int zero(uint64_t addr, uint64_t size);

bool on_write_fault(uint64_t addr);
bool handle_write_fault(int sig, int si_code, uint64_t pc, uint64_t addr);

bool prepare_write(uint64_t addr, uint64_t len);
uint64_t first_protected(uint64_t addr, uint64_t len);
uint32_t ranges_to_search();

struct Region {
  uint64_t lo, hi, offset;
  int prot;
  bool shared;
  uint64_t dev = 0;
  uint64_t inode = 0;
};
bool region(uint64_t at, Region* out);
bool region_from_maps_fd(int fd, uint64_t at, Region* out);
void coalesce_subpage_tails(std::vector<Region>& regs);

void on_unmap(uint64_t addr, uint64_t len);
void note_region(uint64_t addr, uint64_t len);
void forget_region(uint64_t addr, uint64_t len);
void note_fresh(uint64_t addr, uint64_t len);
void on_protect(uint64_t addr, uint64_t len, int new_prot);
inline std::atomic<uint64_t> g_maps_gen{1};
struct MapsChange {
  std::atomic<uint64_t> gen{0}, lo{0}, hi{0};
};
inline constexpr uint64_t kMapsChanges = 512;
inline MapsChange g_maps_changes[kMapsChanges];
inline constexpr uint64_t kMapsChangeBusy = UINT64_MAX;
inline MapsChange* claim_maps_change(uint64_t g) {
  MapsChange& c = g_maps_changes[g % kMapsChanges];
  uint64_t cur = c.gen.load(std::memory_order_relaxed);
  if (cur == kMapsChangeBusy ||
      !c.gen.compare_exchange_strong(cur, kMapsChangeBusy, std::memory_order_acquire, std::memory_order_relaxed))
    return nullptr;
  std::atomic_thread_fence(std::memory_order_release);
  return &c;
}
inline void publish_maps_change(MapsChange* c, uint64_t g, uint64_t lo, uint64_t hi) {
  c->lo.store(lo, std::memory_order_relaxed);
  c->hi.store(hi, std::memory_order_relaxed);
  c->gen.store(g, std::memory_order_release);
}
inline void bump_maps_gen(uint64_t lo, uint64_t hi) {
  const uint64_t g = g_maps_gen.fetch_add(1, std::memory_order_acq_rel) + 1;
  if (MapsChange* c = claim_maps_change(g)) publish_maps_change(c, g, lo, hi);
}
inline void bump_maps_gen() { bump_maps_gen(0, UINT64_MAX); }
void reset_local();
void reset_lock_after_fork();

int logical_prot(uint64_t addr, int host_prot);

}
