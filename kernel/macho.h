// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstddef>
#include <cstdint>

namespace idroid::macho {

inline constexpr uint32_t kMagic64 = 0xFEEDFACF;
inline constexpr uint32_t kCpuTypeArm64 = 0x0100000C;

inline constexpr uint32_t kHeaderSize = 32;
inline constexpr uint32_t kCommandHeaderSize = 8;

struct Header {
  uint32_t magic;
  uint32_t cputype;
  uint32_t cpusubtype;
  uint32_t filetype;
  uint32_t ncmds;
  uint32_t sizeofcmds;
  uint32_t flags;
};

inline Header parse_header(const uint8_t* b) {
  auto u32 = [b](size_t off) {
    uint32_t v;
    __builtin_memcpy(&v, b + off, sizeof v);
    return v;
  };
  return {u32(0), u32(4), u32(8), u32(12), u32(16), u32(20), u32(24)};
}

inline bool commands_in_file(uint32_t sizeofcmds, uint64_t file_size) {
  return file_size >= kHeaderSize && sizeofcmds <= file_size - kHeaderSize;
}

inline uint32_t command_at(const uint8_t* cmds, uint32_t sizeofcmds, uint32_t off, uint32_t* cmd) {
  if (off > sizeofcmds || sizeofcmds - off < kCommandHeaderSize) return 0;
  uint32_t c, size;
  __builtin_memcpy(&c, cmds + off, sizeof c);
  __builtin_memcpy(&size, cmds + off + 4, sizeof size);
  if (size < kCommandHeaderSize || size > sizeofcmds - off) return 0;
  *cmd = c;
  return size;
}

}
