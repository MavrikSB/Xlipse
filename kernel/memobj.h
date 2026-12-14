// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <atomic>
#include <cstdint>

namespace idroid::memobj {

void init();

int make_entry(uint64_t* size, uint64_t offset, uint32_t permission, uint32_t parent, uint32_t* name);

enum class Ledger : uint8_t { kNone, kTagged, kPurgeable };
Ledger ledger_of(uint64_t index);

void port_gone(uint64_t index);

int map_entry(uint64_t index, uint64_t* addr, uint64_t size, uint64_t mask, uint32_t flags,
              uint64_t offset, bool copy, int cur_prot);
int map_entry_remote(int target_task, uint64_t index, uint64_t* addr, uint64_t size, uint64_t mask,
                     uint32_t flags, uint64_t offset, bool copy, int cur_prot);
int remap_remote(int target_task, uint64_t* addr, uint64_t size, uint64_t mask, uint32_t flags,
                 uint64_t src, bool copy, int* cur, int* max);
bool on_remote_fault(uint64_t addr);
void task_gone(int task);

int remap(uint64_t* addr, uint64_t size, uint64_t mask, uint32_t flags, uint64_t src, bool copy,
          int* cur, int* max);

int vm_copy(uint64_t src, uint64_t size, uint64_t dst);

int zero(uint64_t addr, uint64_t size);

bool on_write_fault(uint64_t addr);
bool handle_write_fault(int sig, int si_code, uint64_t pc, uint64_t addr);

bool prepare_write(uint64_t addr, uint64_t len);

struct Region {
  uint64_t lo, hi, offset;
  int prot;
  bool shared;
};
bool region(uint64_t at, Region* out);

void on_unmap(uint64_t addr, uint64_t len);
void note_region(uint64_t addr, uint64_t len);
void forget_region(uint64_t addr, uint64_t len);
void on_protect(uint64_t addr, uint64_t len, int new_prot);
inline std::atomic<uint64_t> g_maps_gen{1};
inline void bump_maps_gen() { g_maps_gen.fetch_add(1, std::memory_order_release); }
void reset_local();
void reset_lock_after_fork();

int logical_prot(uint64_t addr, int host_prot);

}
