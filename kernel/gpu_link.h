// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstdint>

namespace idroid::gpulink {

inline constexpr uint32_t kMagic = 0x4b4c4749;
inline constexpr uint32_t kScalars = 16;
inline constexpr uint32_t kStructMax = 64 * 1024;

enum Op : uint32_t {
  kHello = 1,
  kOpen = 2,
  kAttach = 3,
  kMethod = 4,

  kEventPort = 5,
  kEventExport = 6,
  kEventImport = 7,
  kEventUnname = 8,

  kEventWait = 9,
  kEventSignal = 10,
  kPresent = 11,

  kSurfaceRam = 12,
  kSurfaceLock = 13,
  kSurfaceGone = 14,
  kScalerSurfaceLock = 15,
};

struct Request {
  uint32_t magic;
  uint32_t op;
  uint64_t client;
  uint64_t key;
  uint32_t selector;
  uint32_t scalars_in;
  uint32_t scalars_out;
  uint32_t struct_in_size;
  uint64_t struct_out_max;
  uint64_t in[kScalars];
};

struct Reply {
  int32_t result;
  uint32_t scalars_out;
  uint32_t struct_out_size;
  uint32_t reserved;
  uint64_t client;
  uint64_t key;
  uint64_t map_offset;
  uint64_t map_size;
  uint64_t out[kScalars];
};

}
