// SPDX-License-Identifier: GPL-3.0-or-later

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>

#include "../../kernel/gpu.h"
#include "../../kernel/iosurface.h"
#include "../../kernel/ipc.h"
#include "../../kernel/path.h"
#include "../../kernel/shm.h"
#include "../../kernel/vm.h"

namespace idroid {
char g_exe_path[1024] = "iosurfacetest";
uint32_t g_log_mask = 0;
void logf(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc(10, stderr);
}
[[noreturn]] void fatal(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc(10, stderr);
  abort();
}
namespace path {
const char* shm_dir() { return "/tmp"; }
}
namespace shm {
void* alloc(size_t) { abort(); }
void Lock::lock() {}
void Lock::unlock() {}
}
namespace vm {
uint64_t allocate(uint64_t, uint64_t, uint64_t) { return 0; }
void release(uint64_t, uint64_t) {}
}
namespace ipc {
mig::Kobj kobject_of(uint32_t, uint64_t*) { return mig::Kobj::kNone; }
uint32_t kobject_port(mig::Kobj, uint64_t) { return 0; }
}
namespace gpu {
uint32_t g_rows = 64;
uint32_t surface_row_alignment() { return g_rows; }
bool surface_ram(int*, uint64_t*) { return false; }
bool surface_gone(uint32_t) { return true; }
void surface_lock(uint32_t, bool) {}
}
}

using namespace idroid;

static int failures;

static void check(bool ok, const char* what) {
  if (!ok) {
    fprintf(stderr, "FAIL %s\n", what);
    ++failures;
  } else {
    printf("ok %s\n", what);
  }
}

int main() {
  {
    iosurface::Props p{};
    p.width = 514;
    p.height = 514;
    p.pixel_format = 0x52474241;
    p.bytes_per_row = 2080;
    p.alloc_size = 0x105028;
    check(iosurface::layout(p), "514x514 RGBA tight last row accepted");
    check(p.bytes_per_element == 4 && p.bytes_per_row == 2080, "514x514 RGBA keeps bpe/bpr");
    check(p.alloc_size == vm::round_up(0x105028), "514x514 RGBA page-rounded alloc_size");
  }
  {
    iosurface::Props p{};
    p.width = 514;
    p.height = 514;
    p.pixel_format = 0x52474241;
    p.bytes_per_row = 2080;
    p.alloc_size = 0x105027;
    check(!iosurface::layout(p), "514x514 RGBA 1 byte short refused");
  }

  {
    iosurface::Props p{};
    p.width = 360;
    p.height = 1;
    p.pixel_format = 0x41303038;
    p.alloc_size = 0x168;
    check(iosurface::layout(p), "360x1 A008 tight single row accepted");
    check(p.bytes_per_element == 1 && p.bytes_per_row == 384, "360x1 A008 derives bpe=1 bpr=384");
    check(p.alloc_size == vm::kPage, "360x1 A008 rounds alloc_size to page");
  }
  {
    iosurface::Props p{};
    p.width = 360;
    p.height = 1;
    p.pixel_format = 0x41303038;
    p.alloc_size = 0x167;
    check(!iosurface::layout(p), "360x1 A008 1 byte short refused");
  }

  {
    iosurface::Props p{};
    p.width = 514;
    p.height = 514;
    p.pixel_format = 0x52474241;
    p.bytes_per_row = 2052;
    p.alloc_size = 0x200000;
    check(!iosurface::layout(p), "stride narrower than row_bytes refused");
  }

  {
    iosurface::Props p{};
    p.width = 35;
    p.height = 33;
    p.plane_count = 1;
    p.planes[0] = {35, 33, 0, 0, 0, 2048, 16, 16};
    check(iosurface::layout(p), "tiled plane derives full extent");
    check(p.planes[0].bytes_per_row == 3 * 2048 && p.planes[0].size == 3 * 3 * 2048,
          "tiled plane stride and size");
    check(p.alloc_size == vm::round_up(3 * 3 * 2048), "tiled plane alloc_size");
  }

  {
    iosurface::Props p{};
    p.width = 100;
    p.height = 2;
    p.plane_count = 2;
    p.planes[0] = {100, 2, 0, 128, 128 + 100, 1, 1, 1};
    p.planes[1] = {50, 1, 256, 128, 100, 2, 1, 1};
    p.alloc_size = 256 + 100;
    check(iosurface::layout(p), "multi-plane tight last rows accepted");
    check(p.alloc_size == vm::kPage, "multi-plane alloc_size rounded to page");
  }

  {
    iosurface::Props p{};
    p.alloc_size = 4096;
    check(iosurface::layout(p), "0x0 alloc_size-only surface accepted");
    check(p.alloc_size == vm::kPage, "0x0 alloc_size rounded to page");
  }

  {
    iosurface::Props p{};
    p.width = std::numeric_limits<uint64_t>::max();
    p.height = 2;
    p.bytes_per_element = 4;
    check(!iosurface::layout(p), "overflowing width * bpe refused");
  }
  {
    iosurface::Props p{};
    p.width = 16;
    p.height = std::numeric_limits<uint64_t>::max();
    p.bytes_per_element = 4;
    p.bytes_per_row = 64;
    check(!iosurface::layout(p), "overflowing rows * stride refused");
  }

  {
    iosurface::Props p{};
    p.width = 128;
    p.height = 43;
    p.pixel_format = 0x42475241;
    p.bytes_per_row = 768;
    p.alloc_size = 32768;
    check(iosurface::layout(p), "128x43 BGRA tight to a page boundary accepted");
    check(p.alloc_size >= 43 * 768 && p.alloc_size == vm::round_up(43 * 768),
          "128x43 BGRA backed to full rows");
  }
  {
    iosurface::Props p{};
    p.plane_count = 1;
    p.planes[0] = {128, 43, 0, 768, 32768, 4, 1, 1};
    p.alloc_size = 32768;
    check(iosurface::layout(p) && p.alloc_size == vm::round_up(43 * 768),
          "tight plane to a page boundary backed to full rows");
  }

  {
    iosurface::Props p{};
    p.width = 640;
    p.height = 2;
    p.pixel_format = 0x00000018;
    p.bytes_per_row = 1920;
    p.alloc_size = 3840;
    check(iosurface::layout(p) && p.bytes_per_row == 1920, "640x2 24RGB keeps its 1920-byte stride");
  }
  {
    iosurface::Props p{};
    p.width = 640;
    p.height = 2;
    p.pixel_format = 0x00000018;
    p.bytes_per_row = 1920;
    p.alloc_size = 3839;
    check(!iosurface::layout(p), "640x2 24RGB short of full rows refused");
  }
  gpu::g_rows = 256;
  {
    iosurface::Props p{};
    p.width = 1179;
    p.height = 10;
    p.pixel_format = 0x42475241;
    check(iosurface::layout(p), "1179x10 BGRA at 256");
    check(p.bytes_per_row == 4864 && p.alloc_size == vm::round_up(4864 * 10),
          "1179x10 BGRA rows aligned to 256");
  }
  {
    iosurface::Props p{};
    p.width = 100;
    p.height = 3;
    p.pixel_format = 0x34323076;
    check(iosurface::layout(p), "100x3 420v at 256");
    check(p.planes[0].bytes_per_row == 256 && p.planes[1].bytes_per_row == 256 &&
              p.planes[1].offset == 768,
          "420v rows and second plane's offset aligned to 256");
  }
  {
    iosurface::Props p{};
    p.width = 514;
    p.height = 514;
    p.pixel_format = 0x52474241;
    p.bytes_per_row = 2080;
    p.alloc_size = 0x105028;
    check(iosurface::layout(p) && p.bytes_per_row == 2080, "explicit stride kept at 256");
  }
  {
    iosurface::Props p{};
    p.width = 360;
    p.height = 1;
    p.pixel_format = 0x41303038;
    p.alloc_size = 0x168;
    check(iosurface::layout(p) && p.bytes_per_row == 512, "360x1 A008 derives bpr=512 at 256");
  }
  {
    iosurface::Props p{};
    p.plane_count = 2;
    p.planes[0] = {128, 2, 0, 0, 0, 1, 1, 1};
    p.planes[1] = {64, 1, 256, 0, 0, 1, 1, 1};
    check(iosurface::layout(p), "explicit second plane offset at 256");
    check(p.planes[0].bytes_per_row == 128 && p.planes[0].size == 256 && p.planes[1].offset == 256,
          "first plane keeps 64-byte rows before an explicit offset");
  }
  {
    iosurface::Props p{};
    p.width = 100;
    p.height = 2;
    p.pixel_format = 0x41303038;
    p.alloc_size = 228;
    check(iosurface::layout(p) && p.bytes_per_row == 128, "100x2 A008 of 228 bytes keeps 64-byte rows");
  }
  {
    iosurface::Props p{};
    p.plane_count = 2;
    p.planes[0] = {100, 2, 0, 0, 0, 1, 1, 1};
    p.planes[1] = {50, 1, 0, 0, 0, 2, 1, 1};
    p.alloc_size = 384;
    check(iosurface::layout(p) && p.planes[0].bytes_per_row == 128 && p.planes[1].offset == 256,
          "two planes in 384 bytes keep 64-byte rows");
  }
  {
    iosurface::Props p{};
    p.width = 128;
    p.height = 1;
    p.pixel_format = 0x41303038;
    p.alloc_size = 128;
    check(iosurface::layout(p) && p.bytes_per_row == 256, "128x1 A008 of 128 bytes at 256");
  }
  gpu::g_rows = 64;

  if (failures) {
    fprintf(stderr, "iosurfacetest: %d failed\n", failures);
    return 1;
  }
  printf("iosurfacetest: all ok\n");
  return 0;
}
