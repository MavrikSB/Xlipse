// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace idroid::pacga {


inline bool is_pacga(uint32_t insn) { return (insn & 0xffe0fc00u) == 0x9ac03000u; }



inline bool is_soft_pacga(uint32_t insn) { return (insn & 0xffff8000u) == 0x8000u; }


inline uint32_t decode_soft_pacga(uint32_t insn) {
  return is_soft_pacga(insn) ? (0x9ac03000u | (((insn >> 10) & 31u) << 16) | (insn & 0x3ffu)) : insn;
}



uint64_t code(const uint64_t key[2], uint64_t pointer, uint64_t modifier);






constexpr size_t kRoutineEntry = 40;
constexpr size_t kRoutineBytes = 640;


size_t emit_routine(uint8_t* out, const uint64_t* key);






constexpr size_t kStubBytes = 72;
size_t emit_stub(uint32_t* out, uint64_t at, uint64_t routine, uint64_t site, uint32_t insn);


bool encode_b(uint64_t from, uint64_t to, uint32_t* out);


inline bool decode_b(uint64_t from, uint32_t insn, uint64_t* to) {
  if ((insn & 0xfc000000u) != 0x14000000u) return false;
  const int64_t imm26 = static_cast<int32_t>(insn << 6) >> 6;
  *to = static_cast<uint64_t>(static_cast<int64_t>(from) + imm26 * 4);
  return true;
}


struct Region {
  uint64_t lo = 0;
  uint64_t hi = 0;
  std::atomic<uint64_t> used{0};
};


inline bool region_has_room(const Region& r, size_t bytes, uint64_t* used_out = nullptr) {
  const uint64_t cap = r.hi > r.lo ? r.hi - r.lo : 0;
  const uint64_t used = r.used.load(std::memory_order_relaxed);
  if (used_out) *used_out = used;
  return used <= cap && cap - used >= bytes;
}


inline bool is_stub_branch(uint64_t site, uint32_t insn, const Region* regions, int count) {
  uint64_t target = 0;
  if (!decode_b(site, insn, &target) || (target & 3u) != 0) return false;
  for (int i = 0; i < count; ++i) {
    const Region& r = regions[i];
    const uint64_t used = r.used.load(std::memory_order_acquire);
    const uint64_t cap = r.hi > r.lo ? r.hi - r.lo : 0;
    const uint64_t published = used < cap ? used : cap;
    if (target >= r.lo + kRoutineBytes && target < r.lo + published) return true;
  }
  return false;
}

}
