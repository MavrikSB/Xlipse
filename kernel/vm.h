// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstddef>
#include <cstdint>

namespace idroid::vm {

inline constexpr uint64_t kPage = 0x4000;
inline constexpr uint64_t kGuestLo = 0x100000000ull;
inline constexpr uint64_t kMacLowBase = 1ull << 30;
inline uint64_t g_reserved_lo = kGuestLo;
inline uint64_t g_guest_lo = kGuestLo;
inline uint64_t reserved_lo() { return g_reserved_lo; }
inline uint64_t guest_lo() { return g_guest_lo; }
void set_pagezero(uint64_t size);

inline constexpr uint64_t kGuestHiDefault = 0x1800000000ull;
inline constexpr uint64_t kGuestHiMacLegacy = 0x3000000000ull;
inline constexpr uint64_t kGuestHiMacFallback = 0x4000000000ull;
inline constexpr uint64_t kGuestHiMac = 0x5000000000ull;
inline constexpr uint64_t kGuestHiMax = kGuestHiMac;
inline uint64_t g_guest_hi = kGuestHiDefault;
inline uint64_t guest_hi() { return g_guest_hi; }
inline constexpr uint64_t kSharedRegionBase = 0x180000000ull;
inline constexpr uint64_t kCommpage = 0xFFFFFC000ull;
inline constexpr uint64_t kCommpageRo = 0xFFFFF4000ull;
inline constexpr uint64_t kNestingStart = 0xFC0000000ull;
inline constexpr uint64_t kNestingEnd = 0x1000000000ull;
inline constexpr uint64_t kDefaultRangeEnd = 0x400000000ull;
inline constexpr uint64_t kHeapRangeLo = 0x500000000ull;
inline constexpr uint64_t kHeapRangeHi = 0x780000000ull;
inline constexpr uint64_t kAllocHint = 0x310000000ull;
bool is_heap_tag(uint32_t tag);

inline bool heap_fits_range(uint64_t len, uint64_t align) {
  if (len == 0 || align == 0 || (align & (align - 1)) != 0) return false;
  if (align < kPage) align = kPage;
  if (kHeapRangeLo > UINT64_MAX - (align - 1)) return false;
  const uint64_t first = (kHeapRangeLo + align - 1) & ~(align - 1);
  return first < kHeapRangeHi && len <= kHeapRangeHi - first;
}

inline uint64_t round_up(uint64_t v) { return (v + kPage - 1) & ~(kPage - 1); }
inline uint64_t round_down(uint64_t v) { return v & ~(kPage - 1); }
inline bool in_guest(uint64_t a) { return a >= guest_lo() && a < guest_hi(); }
inline bool range_in_guest_from(uint64_t a, uint64_t len, uint64_t lo) {
  uint64_t hi = guest_hi();
  return a >= lo && a <= hi && len <= hi - a;
}
inline bool range_in_guest(uint64_t a, uint64_t len) {
  return range_in_guest_from(a, len, guest_lo());
}

inline bool mprotect_range(uint64_t addr, uint64_t size, uint64_t* len_out) {
  if ((addr & (kPage - 1)) || size > UINT64_MAX - (kPage - 1)) return false;
  uint64_t len = round_up(size);
  if (!range_in_guest(addr, len)) return false;
  *len_out = len;
  return true;
}

void reserve_all();

void reset();
void before_fork();
void after_fork();

struct Range { uint64_t lo, hi; };

inline Range private_file_tail(uint64_t in_file, uint64_t len, uint64_t host_page) {
  if (in_file == 0 || in_file >= len || host_page == 0 || host_page >= kPage ||
      (host_page & (host_page - 1)) != 0 || (kPage % host_page) != 0)
    return {0, 0};
  const uint64_t host_end = (in_file + host_page - 1) & ~(host_page - 1);
  const uint64_t guest_end = round_up(in_file) < len ? round_up(in_file) : len;
  if (host_end >= guest_end) return {0, 0};
  return {host_end, guest_end};
}
void reset_keeping(const Range* kept, int nkept);
void set_ro_cache_ranges(const Range* ranges, int nranges);
void note_ro_cache_write(uint64_t addr, uint64_t len);
void set_cache_data(const Range* ranges, int nranges);
void note_cache_data_change(uint64_t addr, uint64_t len);
bool cache_data_plain(int index);
bool cache_data_protect(uint64_t addr, uint64_t len, int prot);
bool ro_cache_dirty();
void clear_ro_cache_dirty();

void mark(uint64_t addr, uint64_t len, bool used);
bool is_free(uint64_t addr, uint64_t len);
bool page_free_unlocked(uint64_t addr);
bool fault_is_protection(int si_code, uint64_t addr);
bool claim_if_free(uint64_t addr, uint64_t len);
uint64_t mapped_bytes();

uint64_t allocate(uint64_t len, uint64_t hint = kAllocHint, uint64_t align = kPage, bool heap = false);

void release(uint64_t addr, uint64_t len);

int map_anon(uint64_t* addr, uint64_t size, uint64_t mask, uint32_t flags, int prot);
int map_staged(uint64_t* addr, uint64_t len, uint64_t mask, uint32_t flags, int prot, void* staged);
using PrepareMapping = int (*)(void* context, void** staged);
int map_prepared(uint64_t* addr, uint64_t len, uint64_t mask, uint32_t flags, int prot,
                 PrepareMapping prepare, void* context);
int protect(uint64_t addr, uint64_t size, int prot);
int deallocate(uint64_t addr, uint64_t size);

int reclaim_allocate(uint32_t len, uint32_t max_len, uint64_t* addr_out,
                     uint64_t* timestamp_out);
int reclaim_flush(uint32_t max_entries, uint64_t* bytes_reclaimed_out,
                  uint64_t* timestamp_out);
int reclaim_resize(uint32_t new_len, uint64_t* bytes_reclaimed_out,
                   uint64_t* timestamp_out);
int reclaim_query(uint64_t* addr_out, uint64_t* size_out);
int reclaim_update_accounting(uint64_t* bytes_reclaimed_out, uint64_t* timestamp_out);
void reset_reclaim_lock_after_fork();
void share_before_fork();
void share_after_fork();

bool write_code(uint64_t addr, const void* bytes, size_t n, bool cache_kept = false);

bool make_shareable(uint64_t addr, uint64_t len, int prot, int backing_fd = -1);
bool share_at(uint64_t src, uint64_t len, uint64_t dst);
bool write_held(uint64_t addr);

}
