// SPDX-License-Identifier: GPL-3.0-or-later



#pragma once
#include <cstddef>
#include <cstdint>

namespace idroid::vm {

inline constexpr uint64_t kPage = 0x4000;
inline constexpr uint64_t kGuestLo = 0x100000000ull;    



inline constexpr uint64_t kGuestHiDefault = 0x1800000000ull;  
inline constexpr uint64_t kGuestHiMac = 0x3000000000ull;      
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

inline uint64_t round_up(uint64_t v) { return (v + kPage - 1) & ~(kPage - 1); }
inline uint64_t round_down(uint64_t v) { return v & ~(kPage - 1); }
inline bool in_guest(uint64_t a) { return a >= kGuestLo && a < guest_hi(); }
inline bool range_in_guest(uint64_t a, uint64_t len) {
  uint64_t hi = guest_hi();
  return a >= kGuestLo && a <= hi && len <= hi - a;
}


void reserve_all();


void reset();

struct Range { uint64_t lo, hi; };  


void reset_keeping(const Range* kept, int nkept);


void set_ro_cache_ranges(const Range* ranges, int nranges);
void note_ro_cache_write(uint64_t addr, uint64_t len);
bool ro_cache_dirty();
void clear_ro_cache_dirty();


void mark(uint64_t addr, uint64_t len, bool used);
bool is_free(uint64_t addr, uint64_t len);

uint64_t mapped_bytes();



uint64_t allocate(uint64_t len, uint64_t hint = kAllocHint, uint64_t align = kPage);


void release(uint64_t addr, uint64_t len);



int map_anon(uint64_t* addr, uint64_t size, uint64_t mask, uint32_t flags, int prot);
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





bool write_code(uint64_t addr, const void* bytes, size_t n);





bool make_shareable(uint64_t addr, uint64_t len, int prot);


bool share_at(uint64_t src, uint64_t len, uint64_t dst);


bool write_held(uint64_t addr);

}  
