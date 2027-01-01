// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstdint>

#include "vm.h"

namespace idroid::loader {

struct SharedCache {
  uint64_t base = 0;
  uint64_t size = 0;
  uint8_t uuid[16] = {};
  uint64_t dyld_entry = 0;
  uint64_t dyld_mh = 0;
  uint64_t dev = 0, ino = 0;
  uint64_t dynamic_offset = 0, dynamic_size = 0;
};
extern SharedCache g_cache;
extern uint32_t g_platform;
extern vm::Range g_pacga_keep;
inline bool is_macos() { return g_platform == 1; }

void register_file(uint64_t dev, uint64_t ino, const char* guest_path);
const char* known_path(uint64_t dev, uint64_t ino);

inline constexpr char kDyldTextName[] = "/dyld-text";
const char* cache_region_path(const char* name, uint64_t lo, uint64_t hi, uint64_t& off);

const char* shared_cache_dir();
void map_shared_cache(const char* guest_dir);
void reset_and_map_shared_cache(const char* guest_dir);
void patch_pacga(uint64_t site, uint32_t insn);
bool is_pacga_branch(uint64_t site, uint32_t insn);

void corecrypto_trap(uint64_t pc);

struct Image {
  uint64_t mh = 0;
  uint64_t entry = 0;
  uint64_t all_image_info_addr = 0;
  uint64_t all_image_info_size = 0;
  uint64_t dev = 0, ino = 0;
  uint32_t platform = 2;
  uint8_t uuid[16] = {};
  uint8_t cdhash[20] = {};
  bool has_cdhash = false;
};
int map_dylinker(const char* guest_path, Image* out);
void rewrite_tpidrro(uint64_t addr, uint64_t len);
int map_executable(const char* guest_path, Image* out);
void start_cache_prefetch();
int ro_cache_ranges(const vm::Range** ranges);
void stop_cache_prefetch();

uint64_t build_stack(const Image& exe, const char* guest_path, int argc, const char* const* argv,
                     const char* const* envp, uint64_t* stack_lo, uint64_t* stack_hi, uint32_t main_thread_port);

}
