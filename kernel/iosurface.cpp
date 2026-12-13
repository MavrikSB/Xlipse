// SPDX-License-Identifier: GPL-3.0-or-later

#include "iosurface.h"
#include "display_scale.h"

#include <mutex>
#include <condition_variable>
#include <signal.h>
#include "signals.h"
#include <new>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

#include "gpu.h"
#include "ipc.h"
#include "log.h"
#include "path.h"
#include "shm.h"
#include "vm.h"

namespace idroid { extern char g_exe_path[1024]; }

namespace idroid::iosurface {
namespace {

constexpr int32_t kIOReturnBadArgument = static_cast<int32_t>(0xe00002c2);
constexpr int32_t kIOReturnNoMemory = static_cast<int32_t>(0xe00002bd);
constexpr int32_t kIOReturnNotFound = static_cast<int32_t>(0xe00002f0);
constexpr int32_t kIOReturnUnsupported = static_cast<int32_t>(0xe00002c7);

constexpr int kMaxSurfaces = 4096;
constexpr uint64_t kStatePage = vm::kPage;
constexpr uint64_t kState2 = 0x2000;

constexpr uint64_t kStRegistryId = 0x0, kStSeed = 0xc, kStUseCount = 0x18, kStDisplayable = 0x2d;
constexpr uint64_t kStOnGpu = kStatePage - 8;

struct Surface {
  bool used;
  uint32_t id;
  int32_t refs;
  Props p;
  bool in_ram;
  bool dying;
  bool on_gpu;
  uint64_t ram_at, ram_len;
};

struct Table {
  shm::Lock lock;
  uint32_t next_id;
  Surface s[kMaxSurfaces];
};

Table* g;

struct Local {
  uint32_t id;
  uint64_t addr, len;
  int refs;
  bool in_ram;
  uint64_t ram_at;
};
std::mutex g_local_lock;
std::vector<Local> g_local;

void file_of(uint32_t id, char* out, size_t cap) {
  snprintf(out, cap, "%s/ios-%u", path::shm_dir(), id);
}

Surface* find(uint32_t id) {
  for (auto& s : g->s)
    if (s.used && !s.dying && s.id == id) return &s;
  return nullptr;
}

bool ram_room(uint64_t len, uint64_t size, uint64_t* at) {
  static thread_local std::vector<std::pair<uint64_t, uint64_t>> taken;
  taken.clear();
  for (const auto& s : g->s)
    if (s.used && s.in_ram) taken.emplace_back(s.ram_at, s.ram_len);
  std::sort(taken.begin(), taken.end());
  uint64_t from = 0;
  for (const auto& [start, bytes] : taken) {
    if (start >= from && start - from >= len) break;
    if (start + bytes > from) from = start + bytes;
  }
  if (from > size || len > size - from) return false;
  *at = from;
  return true;
}

bool local(uint32_t id, Local* out) {
  std::lock_guard<std::mutex> hold(g_local_lock);
  for (auto& l : g_local)
    if (l.id == id) { *out = l; return true; }
  return false;
}

uint64_t align(uint64_t v, uint64_t a) { return (v + a - 1) / a * a; }

constexpr uint64_t kRowAlign = 64;

bool layout_rows(uint64_t width, uint64_t height, uint64_t ew, uint64_t eh, uint64_t bytes,
                 uint64_t row_align, bool bytes_known, uint64_t lead, uint64_t& stride, uint64_t& size,
                 uint64_t& extent) {
  const uint64_t columns = width / ew + (width % ew != 0);
  const uint64_t rows = height / eh + (height % eh != 0);
  uint64_t row_bytes;
  if (__builtin_mul_overflow(columns, bytes, &row_bytes)) return false;
  if (!stride) {
    if (row_bytes > UINT64_MAX - (row_align - 1)) return false;
    stride = align(row_bytes, row_align);
  } else if (!bytes_known) {
    row_bytes = stride;
  } else if (rows && stride < row_bytes) {
    return false;
  }
  if (__builtin_mul_overflow(rows, stride, &extent)) return false;
  if (!size) {
    if (lead > UINT64_MAX - extent) return false;
    size = lead + extent;
    return true;
  }
  const uint64_t min_extent = rows ? (rows - 1) * stride + row_bytes : 0;
  return lead <= size && min_extent <= size - lead;
}

bool attach(uint32_t id, uint64_t alloc_size, bool create, Local* out, bool in_ram = false, uint64_t ram_at = 0) {
  std::lock_guard<std::mutex> hold(g_local_lock);
  for (auto& l : g_local)
    if (l.id == id) { l.refs++; *out = l; return true; }
  char f[path::kMax + 64];
  uint64_t len = kStatePage + alloc_size;
  int fd = -1;
  uint64_t ram_size = 0;
  if (in_ram) {
    if (!gpu::surface_ram(&fd, &ram_size) || ram_at > ram_size || len > ram_size - ram_at) {
      logf("ikernel: IOSurface %u: no surface RAM here for its %llu bytes at %#llx", id, (unsigned long long)len,
           (unsigned long long)ram_at);
      return false;
    }
  } else {
    if (create) mkdir(path::shm_dir(), 0777);
    file_of(id, f, sizeof f);
    fd = open(f, create ? O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC : O_RDWR | O_CLOEXEC, 0600);
    if (fd < 0 || (create && ftruncate(fd, static_cast<off_t>(len)) != 0)) {
      logf("ikernel: IOSurface %u: %s: %s", id, f, strerror(errno));
      if (fd >= 0) close(fd);
      return false;
    }
  }
  uint64_t addr = vm::allocate(len, vm::kHeapRangeLo);
  void* r = addr ? mmap(reinterpret_cast<void*>(addr), len, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, fd,
                        static_cast<off_t>(in_ram ? ram_at : 0))
                 : MAP_FAILED;
  if (!in_ram) close(fd);
  if (r == MAP_FAILED) {
    if (addr) vm::release(addr, len);
    return false;
  }
  g_local.push_back({id, addr, len, 1, in_ram, ram_at});
  *out = g_local.back();
  return true;
}

void detach(uint32_t id) {
  std::lock_guard<std::mutex> hold(g_local_lock);
  for (size_t i = 0; i < g_local.size(); ++i) {
    if (g_local[i].id != id) continue;
    if (--g_local[i].refs > 0) return;
    vm::release(g_local[i].addr, g_local[i].len);
    g_local.erase(g_local.begin() + static_cast<long>(i));
    return;
  }
}

void drop_global(uint32_t id) {
  bool gone = false, in_ram = false, on_gpu = false;
  uint64_t ram_at = 0, ram_len = 0;
  {
    shm::Hold h(g->lock);
    Surface* s = find(id);
    if (s && --s->refs <= 0) {
      gone = true;
      in_ram = s->in_ram, on_gpu = s->on_gpu, ram_at = s->ram_at, ram_len = s->ram_len;
      if (in_ram) s->dying = true;
      else s->used = false;
    }
  }
  if (!gone) return;
  if (!in_ram) {
    char f[path::kMax + 64];
    file_of(id, f, sizeof f);
    unlink(f);
    return;
  }
  if (on_gpu && !gpu::surface_gone(id)) {
    logf("ikernel: IOSurface %u is gone and the GPU's host still uses its pixels: their %llu bytes stay unused",
         id, (unsigned long long)ram_len);
    return;
  }
  int fd = -1;
  uint64_t ram_size = 0;
  if (gpu::surface_ram(&fd, &ram_size))
    fallocate(fd, FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE, static_cast<off_t>(ram_at), static_cast<off_t>(ram_len));
  shm::Hold h(g->lock);
  for (auto& s : g->s)
    if (s.used && s.dying && s.id == id) s.used = false;
}

void reply(const Props& p, uint32_t id, const Local& l, std::vector<uint8_t>& out) {
  uint32_t n = p.plane_count ? p.plane_count : 1;
  out.assign(0x88 + n * 0x98ull, 0);
  uint8_t* b = out.data();
  auto u64 = [&](size_t off, uint64_t v) { memcpy(b + off, &v, 8); };
  auto u32 = [&](size_t off, uint32_t v) { memcpy(b + off, &v, 4); };
  auto u16 = [&](size_t off, uint16_t v) { memcpy(b + off, &v, 2); };
  u64(0x00, l.addr + kStatePage);
  u64(0x08, l.addr);
  u64(0x10, l.addr + kState2);
  u32(0x18, id);
  u64(0x20, p.alloc_size);
  u64(0x28, p.width);
  u64(0x30, p.height);
  u64(0x38, p.bytes_per_row);
  u64(0x40, p.offset);
  u32(0x48, p.pixel_format);
  u32(0x58, p.plane_count);
  u16(0x60, p.bytes_per_element);
  b[0x62] = p.element_width;
  b[0x63] = p.element_height;
  u32(0x64, p.cache_mode);
  u64(0x78, 0x100001000ull + id);
  for (uint32_t i = 0; i < p.plane_count; ++i) {
    size_t o = 0x88 + i * 0x98ull;
    const Plane& pl = p.planes[i];
    u64(o + 0x00, pl.width);
    u64(o + 0x08, pl.height);
    u64(o + 0x10, pl.base);
    u64(o + 0x18, pl.offset);
    u64(o + 0x20, pl.bytes_per_row);
    u64(o + 0x28, pl.size);
    u16(o + 0x30, pl.bytes_per_element);
    b[o + 0x32] = pl.element_width;
    b[o + 0x33] = pl.element_height;
  }
}

std::atomic<uint32_t>* word(const Local& l, uint64_t off) {
  return reinterpret_cast<std::atomic<uint32_t>*>(l.addr + off);
}

int32_t lookup(uint32_t id, std::vector<uint8_t>& out) {
  Props p;
  bool in_ram;
  uint64_t ram_at;
  {
    shm::Hold h(g->lock);
    Surface* s = find(id);
    if (!s) return kIOReturnNotFound;
    s->refs++;
    p = s->p;
    in_ram = s->in_ram, ram_at = s->ram_at;
  }
  Local l;
  if (!attach(id, p.alloc_size, false, &l, in_ram, ram_at)) { drop_global(id); return kIOReturnNoMemory; }
  reply(p, id, l, out);
  return 0;
}

}

namespace {

void compress_normalize(Props& p) {
  auto clear_compressed_single = [&](uint32_t linear_fmt, uint16_t bpe) {
    if (p.plane_count) {
      if (!p.width) p.width = p.planes[0].width;
      if (!p.height) p.height = p.planes[0].height;
    }
    p.pixel_format = linear_fmt;
    p.plane_count = 0;
    p.offset = 0;
    p.bytes_per_row = 0;
    p.alloc_size = 0;
    p.bytes_per_element = bpe;
    p.element_width = 1;
    p.element_height = 1;
  };
  switch (p.pixel_format) {
    case 0x26424741: clear_compressed_single(0x42475241, 4); break;
    case 0x26526841: clear_compressed_single(0x52476841, 8); break;
    case 0x26773372: clear_compressed_single(0x77333072, 4); break;
    case 0x26623338: {
      p.pixel_format = 0x62336138;
      p.alloc_size = 0;
      p.bytes_per_row = 0;
      p.bytes_per_element = 0;
      p.element_width = 1;
      p.element_height = 1;
      if (!p.plane_count) {
        p.plane_count = 2;
        p.planes[0] = {p.width, p.height, 0, 0, 0, 4, 1, 1};
        p.planes[1] = {p.width, p.height, 0, 0, 0, 1, 1, 1};
      } else {
        for (uint32_t i = 0; i < p.plane_count && i < 4; ++i) {
          Plane& pl = p.planes[i];
          if (!pl.width) pl.width = p.width;
          if (!pl.height) pl.height = p.height;
          pl.base = 0;
          pl.has_base = false;
          pl.offset = 0;
          pl.bytes_per_row = 0;
          pl.size = 0;
          pl.element_width = 1;
          pl.element_height = 1;
        }
        p.planes[0].bytes_per_element = 4;
        if (p.plane_count > 1) p.planes[1].bytes_per_element = 1;
      }
      break;
    }
    default: break;
  }
}

bool layout_at(Props& p, uint64_t row_align) {
  compress_normalize(p);
  if (!p.pixel_format && !p.bytes_per_element && !p.plane_count && !p.alloc_size) p.pixel_format = 0x42475241;
  if (!p.element_width) p.element_width = 1;
  if (!p.element_height) p.element_height = 1;
  bool biplanar = p.pixel_format == 0x34323076 || p.pixel_format == 0x34323066 ||
                  p.pixel_format == 0x78343230 || p.pixel_format == 0x78663230;
  if (biplanar && !p.plane_count) {
    bool ten = (p.pixel_format >> 24) == 'x';
    p.plane_count = 2;
    p.planes[0] = {p.width, p.height, 0, 0, 0, static_cast<uint16_t>(ten ? 2 : 1), 1, 1};
    p.planes[1] = {(p.width + 1) / 2, (p.height + 1) / 2, 0, 0, 0, static_cast<uint16_t>(ten ? 4 : 2), 1, 1};
  }
  if (p.plane_count > 4) return false;
  uint64_t backed = 0;
  if (p.plane_count) {
    p.offset = 0;
    uint64_t at = 0;
    for (uint32_t i = 0; i < p.plane_count; ++i) {
      Plane& pl = p.planes[i];
      if (!pl.element_width) pl.element_width = 1;
      if (!pl.element_height) pl.element_height = 1;
      const bool bytes_known = pl.bytes_per_element != 0;
      if (!pl.bytes_per_element) pl.bytes_per_element = 1;
      if (pl.has_base) {
        if (!pl.offset) pl.offset = pl.base;
        if (pl.base > pl.offset) return false;
      } else {
        if (!pl.offset && i) pl.offset = align(at, row_align);
        pl.base = pl.offset;
      }
      const uint64_t lead = pl.offset - pl.base;
      uint64_t extent;
      if (!layout_rows(pl.width, pl.height, pl.element_width, pl.element_height, pl.bytes_per_element,
                       row_align, bytes_known, lead, pl.bytes_per_row, pl.size, extent)) return false;
      if (pl.base > (1ull << 31) || pl.size > (1ull << 31) - pl.base) return false;
      if (pl.offset > (1ull << 31) || extent > (1ull << 31) - pl.offset) return false;
      at = std::max(at, pl.base + pl.size);
      backed = std::max(backed, std::max(pl.base + pl.size, pl.offset + extent));
    }
    if (!p.alloc_size) p.alloc_size = at;
    if (p.alloc_size < at) return false;
    if (!p.bytes_per_row) p.bytes_per_row = p.planes[0].bytes_per_row;
    if (!p.bytes_per_element) p.bytes_per_element = p.planes[0].bytes_per_element;
  } else {
    bool bytes_known = true;
    if (!p.bytes_per_element) {
      switch (p.pixel_format) {
        case 0x4c303038: case 0x41303038: p.bytes_per_element = 1; break;
        case 0x4c303068: case 0x4c303136: case 0x32433038: p.bytes_per_element = 2; break;
        case 0x32433066: case 0x52476841: p.bytes_per_element = 8; break;
        case 0x52476641: p.bytes_per_element = 16; break;
        case 0x42475241: case 0x52474241: case 0x77333072: p.bytes_per_element = 4; break;
        default: p.bytes_per_element = 4; bytes_known = false;
      }
    }
    if (!layout_rows(p.width, p.height, p.element_width, p.element_height, p.bytes_per_element,
                     row_align, bytes_known, p.offset, p.bytes_per_row, p.alloc_size, backed)) return false;
    if (p.offset > (1ull << 31) || backed > (1ull << 31) - p.offset) return false;
    backed += p.offset;
  }
  if (p.alloc_size && p.alloc_size < backed) p.alloc_size = backed;
  if (!p.alloc_size) p.alloc_size = vm::kPage;
  if (p.alloc_size > (1ull << 31)) return false;
  p.alloc_size = vm::round_up(p.alloc_size);
  return true;
}

bool planes_overlap(const Props& p) {
  for (uint32_t i = 0; i < p.plane_count; ++i)
    for (uint32_t j = i + 1; j < p.plane_count; ++j) {
      const Plane& a = p.planes[i];
      const Plane& b = p.planes[j];
      if (a.size && b.size && a.base < b.base + b.size && b.base < a.base + a.size) return true;
    }
  return false;
}

}

bool layout(Props& p) {
  const uint64_t host = gpu::surface_row_alignment();
  if (host > kRowAlign) {
    Props wide = p;
    if (layout_at(wide, host) && !planes_overlap(wide)) {
      p = wide;
      return true;
    }
  }
  return layout_at(p, kRowAlign) && !planes_overlap(p);
}

void port_gone(uint32_t id) { drop_global(id); }

void init() {
  if (!g) g = shm::make<Table>();
  g->next_id = 1;
}

static std::atomic<uint32_t> g_fails_logged{0};
static std::atomic<uint32_t> g_fallbacks_logged{0};

void reset() {
  new (&g_local_lock) std::mutex();
  g_local.clear();
  g_fails_logged = 0;
  g_fallbacks_logged = 0;
}

struct ScaleWorker;
static std::atomic<ScaleWorker*> g_scaler{};

void reset_after_fork() {
  g_scaler.store(nullptr);
  new (&g_local_lock) std::mutex();
  g_fails_logged = 0;
  g_fallbacks_logged = 0;
}

void create_failed(const char* why, const Props& p, int32_t ret, bool fallback = false) {
  const uint32_t limit = fallback ? 4 : 32;
  uint32_t n = ++(fallback ? g_fallbacks_logged : g_fails_logged);
  if (n > limit) return;
  const char* base = strrchr(g_exe_path, '/');
  char fmt[5] = {static_cast<char>(p.pixel_format >> 24), static_cast<char>(p.pixel_format >> 16),
                 static_cast<char>(p.pixel_format >> 8), static_cast<char>(p.pixel_format), 0};
  for (char& c : fmt)
    if (c && (c < 0x20 || c > 0x7e)) c = '?';
  logf("ikernel: %s: IOSurface create refused (%s): %llux%llu fmt %#x '%s' planes %u bpr %llu bpe %u size %#llx: %#x%s",
       base ? base + 1 : g_exe_path, why, (unsigned long long)p.width, (unsigned long long)p.height,
       p.pixel_format, fmt, p.plane_count, (unsigned long long)p.bytes_per_row, p.bytes_per_element,
       (unsigned long long)p.alloc_size, static_cast<uint32_t>(ret),
       n == limit ? " (no more of these from this process)" : "");
}

int32_t method(uint32_t selector, const std::vector<uint64_t>& in, const std::string& struct_in,
               const Props* props, std::vector<uint64_t>& out, std::vector<uint8_t>& struct_out) {
  switch (selector) {
    case 0: {
      if (!props) return kIOReturnBadArgument;
      Props p = *props;
      compress_normalize(p);
      if ((p.pixel_format >> 24) == '&') {
        create_failed("compressed format, retried linear", *props, kIOReturnUnsupported, true);
        return kIOReturnUnsupported;
      }
      if (!layout(p)) {
        create_failed("no layout", p, kIOReturnBadArgument);
        return kIOReturnBadArgument;
      }
      uint32_t id = 0;
      int ram_fd = -1;
      uint64_t ram_size = 0, ram_at = 0;
      const uint64_t ram_len = kStatePage + p.alloc_size;
      bool in_ram = gpu::surface_ram(&ram_fd, &ram_size);
      {
        shm::Hold h(g->lock);
        in_ram = in_ram && ram_room(ram_len, ram_size, &ram_at);
        for (auto& s : g->s)
          if (!s.used) {
            id = g->next_id++;
            s = {true, id, 1, p, in_ram, false, false, ram_at, ram_len};
            break;
          }
      }
      if (!id) {
        create_failed("surface table full", p, kIOReturnNoMemory);
        return kIOReturnNoMemory;
      }
      Local l;
      if (!attach(id, p.alloc_size, true, &l, in_ram, ram_at)) {
        drop_global(id);
        create_failed("cannot map its memory", p, kIOReturnNoMemory);
        return kIOReturnNoMemory;
      }
      uint64_t rid = 0x100001000ull + id;
      memcpy(reinterpret_cast<void*>(l.addr + kStRegistryId), &rid, 8);
      *reinterpret_cast<uint8_t*>(l.addr + kStDisplayable) = 1;
      word(l, kStSeed)->store(1);
      reply(p, id, l, struct_out);
      ILOG(kMissing, "IOSurface create id %u %llux%llu fmt %#x planes %u size %#llx at %#llx", id,
           (unsigned long long)p.width, (unsigned long long)p.height, p.pixel_format, p.plane_count,
           (unsigned long long)p.alloc_size, (unsigned long long)l.addr);
      return 0;
    }
    case 4:
      if (in.empty()) return kIOReturnBadArgument;
      return lookup(static_cast<uint32_t>(in[0]), struct_out);
    case 13: {
      struct_out.assign(40, 0);
      const uint32_t mask = gpu::surface_row_alignment() - 1;
      uint32_t align_masks[2] = {mask, mask};
      memcpy(struct_out.data(), align_masks, sizeof align_masks);
      uint64_t v[3] = {16384ull * 16, 16384, 16384};
      memcpy(struct_out.data() + 8, v, sizeof v);
      uint16_t one = 1;
      memcpy(struct_out.data() + 0x22, &one, 2);
      return 0;
    }
    case 34: {
      if (in.empty()) return kIOReturnBadArgument;
      uint64_t id = 0;
      if (ipc::kobject_of(static_cast<uint32_t>(in[0]), &id) != mig::Kobj::kIoSurface) return kIOReturnBadArgument;
      return lookup(static_cast<uint32_t>(id), struct_out);
    }
    case 35: {
      if (in.empty()) return kIOReturnBadArgument;
      {
        shm::Hold h(g->lock);
        Surface* s = find(static_cast<uint32_t>(in[0]));
        if (!s) return kIOReturnNotFound;
        s->refs++;
      }
      if (out.empty()) out.resize(1);
      out[0] = ipc::kobject_port(mig::Kobj::kIoSurface, in[0]);
      return 0;
    }
    case 33: {
      if (in.size() != 3 || in[1] > 4) return kIOReturnBadArgument;
      Local l;
      if (!local(static_cast<uint32_t>(in[0]), &l)) return kIOReturnNotFound;
      auto* times = reinterpret_cast<uint64_t*>(l.addr + kState2);
      __atomic_store_n(times + in[1], in[2], __ATOMIC_RELEASE);
      return 0;
    }
    case 58: {
      if (in.size() != 5 || out.size() < 3) return kIOReturnBadArgument;
      Local l;
      if (!local(static_cast<uint32_t>(in[0]), &l)) return kIOReturnNotFound;
      out.assign(3, 0);
      return 0;
    }
    case 5: case 9: case 11: case 12: case 17: case 18: case 19: case 20: case 21: case 22: case 24:
    case 27: case 31: case 43: case 44: case 50: case 52: case 54:
      return 0;
    default:
      return kIOReturnUnsupported;
  }
}

uint64_t trap(uint32_t index, const uint64_t* p) {
  uint32_t id = static_cast<uint32_t>(p[0]);
  switch (index) {
    case 0: case 1: {
      Local l;
      if (!local(id, &l)) return static_cast<uint32_t>(kIOReturnNotFound);
      auto* n = reinterpret_cast<std::atomic<uint64_t>*>(l.addr + kStUseCount);
      if (index == 0) n->fetch_add(1);
      else if (n->load()) n->fetch_sub(1);
      return 0;
    }
    case 2: case 3: {
      Local l;
      if (!local(id, &l)) return static_cast<uint32_t>(kIOReturnNotFound);
      bool read_only = p[1] & 1;
      if (index == 2 && word(l, kStOnGpu)->load(std::memory_order_relaxed)) gpu::surface_lock(id, read_only);
      uint32_t seed = (index == 3 && !read_only) ? word(l, kStSeed)->fetch_add(1) + 1 : word(l, kStSeed)->load();
      if (p[2]) memcpy(reinterpret_cast<void*>(p[2]), &seed, 4);
      return 0;
    }
    case 4: {
      Local l;
      return local(id, &l) ? 0 : static_cast<uint32_t>(kIOReturnNotFound);
    }
    case 5: {
      Local l;
      if (!local(id, &l)) return static_cast<uint32_t>(kIOReturnNotFound);
      detach(id);
      drop_global(id);
      return 0;
    }
    case 8: case 9:
      return 0;
    default:
      ILOG(kMissing, "IOSurface trap %u", index);
      return static_cast<uint32_t>(kIOReturnUnsupported);
  }
}

bool hold(uint32_t id, Props* layout_out, void** base) {
  Props p;
  bool in_ram;
  uint64_t ram_at;
  {
    shm::Hold h(g->lock);
    Surface* s = find(id);
    if (!s) return false;
    p = s->p;
    s->refs++;
    in_ram = s->in_ram, ram_at = s->ram_at;
  }
  Local l;
  if (!attach(id, p.alloc_size, false, &l, in_ram, ram_at)) { drop_global(id); return false; }
  *layout_out = p;
  *base = reinterpret_cast<void*>(l.addr + kStatePage);
  return true;
}

void unhold(uint32_t id) {
  detach(id);
  drop_global(id);
}

bool pages_for_gpu(uint32_t id, uint64_t base, uint64_t length, uint64_t* at, uint64_t* pages_length) {
  Local l;
  if (!local(id, &l) || !l.in_ram || base != l.addr + kStatePage || length > l.len - kStatePage) return false;
  {
    shm::Hold h(g->lock);
    Surface* s = find(id);
    if (!s || !s->in_ram) return false;
    s->on_gpu = true;
  }
  word(l, kStOnGpu)->store(1);
  *at = l.ram_at + kStatePage;
  *pages_length = l.len - kStatePage;
  return true;
}

void cpu_reads(uint32_t id) {
  Local l;
  if (local(id, &l) && word(l, kStOnGpu)->load(std::memory_order_relaxed)) gpu::surface_lock(id, true);
}

namespace {
struct DisplayPreview {
  std::mutex lock;
  std::condition_variable changed;
  std::string pending;
  int fd = -1;
  bool started = false;

  static void* run(void* arg) {
    auto& self = *static_cast<DisplayPreview*>(arg);
    sigset_t blocked;
    sigemptyset(&blocked);
    sigaddset(&blocked, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &blocked, nullptr);
    std::unique_lock<std::mutex> hold(self.lock);
    for (;;) {
      self.changed.wait(hold, [&] { return !self.pending.empty(); });
      std::string frame;
      frame.swap(self.pending);
      int pipe = self.fd;
      hold.unlock();
      size_t sent = 0;
      while (sent < frame.size()) {
        ssize_t n = write(pipe, frame.data() + sent, frame.size() - sent);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        sent += n;
      }
      hold.lock();
      if (sent != frame.size()) {
        close(self.fd);
        self.fd = -1;
        self.pending.clear();
      }
    }
  }

  void submit(const char* path, const Props& s, const uint8_t* pixels, const Props& d) {
    std::lock_guard<std::mutex> guard(lock);
    if (fd < 0) {
      fd = open(path, O_WRONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
      if (fd < 0) return;
      struct stat st{};
      if (fstat(fd, &st) || !S_ISFIFO(st.st_mode) || st.st_uid != getuid() ||
          (st.st_mode & 077) || fcntl(fd, F_SETFL, 0)) {
        close(fd);
        fd = -1;
        return;
      }
    }
    if (!started) {
      pthread_t thread;
      if (create_host_thread(&thread, nullptr, run, this)) { close(fd); fd = -1; return; }
      pthread_detach(thread);
      started = true;
    }
    uint32_t w = d.width / 2, h = d.height / 2;
    pending = "P6\n" + std::to_string(w) + " " + std::to_string(h) + "\n255\n";
    size_t pos = pending.size();
    pending.resize(pos + w*h*3);
    for (uint32_t j = 0; j < h; ++j) {
      auto* row = pixels + ((2*j+1)*s.height / d.height) * s.bytes_per_row;
      for (uint32_t i = 0; i < w; ++i) {
        auto* p = row + 4 * (((4*i+1)*s.width) / (2*d.width));
        pending[pos++] = p[2];
        pending[pos++] = p[1];
        pending[pos++] = p[0];
      }
    }
    changed.notify_one();
  }
};
}

struct ScaleWorker {
  struct Job {
    const Props& s;
    const uint8_t* pixels;
    const Props& d;
    uint8_t* out;
    std::atomic<uint32_t> next{0};

    void convert() {
      constexpr uint32_t rows = 48;
      for (;;) {
        const uint32_t first = next.fetch_add(rows, std::memory_order_relaxed);
        if (first >= d.height) return;
        scale_rows<true>(s, pixels, d, out, first, std::min<uint32_t>(first + rows, d.height));
      }
    }
  };

  std::mutex lock;
  std::condition_variable changed;
  Job* pending = nullptr;
  bool active = false, started = false, busy = false;

  static void* run(void* arg) {
    auto& w = *static_cast<ScaleWorker*>(arg);
    std::unique_lock hold(w.lock);
    for (;;) {
      w.changed.wait(hold, [&] { return w.pending != nullptr; });
      Job* job = w.pending;
      w.active = true;
      hold.unlock();
      job->convert();
      hold.lock();
      w.active = false;
      w.pending = nullptr;
      w.changed.notify_one();
    }
  }

  bool convert(Job& job) {
    std::unique_lock hold(lock, std::try_to_lock);
    if (!hold || busy) return false;
    if (!started) {
      pthread_t thread;
      if (create_host_thread(&thread, nullptr, run, this)) return false;
      pthread_detach(thread);
      started = true;
    }
    busy = true;
    pending = &job;
    changed.notify_one();
    hold.unlock();
    job.convert();
    hold.lock();
    if (pending == &job && !active) pending = nullptr;
    changed.wait(hold, [&] { return !pending; });
    busy = false;
    return true;
  }
};

static void convert_display(const Props& s, const uint8_t* pixels, const Props& d, uint8_t* out) {
  if (d.width == s.width && d.width * d.height >= 1280 * 720) {
    auto* worker = g_scaler.load();
    if (!worker) {
      auto* candidate = new ScaleWorker;
      if (g_scaler.compare_exchange_strong(worker, candidate)) worker = candidate;
      else delete candidate;
    }
    ScaleWorker::Job job{s, pixels, d, out};
    if (worker->convert(job)) return;
  }
  scale_bgra_420f(s, pixels, d, out);
}

bool scale_display(uint32_t src, uint32_t dst, bool source_synchronized) {
  Props s{}, d{};
  void *a, *b;
  if (src == dst || !hold(src, &s, &a)) return false;
  if (!hold(dst, &d, &b)) { unhold(src); return false; }
  bool ok = can_scale(s, d);
  if (ok) {
    if (!source_synchronized) cpu_reads(src);
    {
      static std::atomic<uint64_t> previous{};
      const uint64_t layout = (s.width << 48) | (s.height << 32) | (d.width << 16) | d.height;
      if (previous.exchange(layout) != layout)
        logf("screen layout %ux%u -> %ux%u", unsigned(s.width), unsigned(s.height),
             unsigned(d.width), unsigned(d.height));
    }
    uint64_t args[] = {dst, 0, 0};
    trap(2, args);
    auto* pixels = static_cast<const uint8_t*>(a);
    convert_display(s, pixels, d, static_cast<uint8_t*>(b));
    trap(3, args);
    const char* preview = getenv("IDROID_DISPLAY_PREVIEW");
    if (preview && d.width <= 2560 && d.height <= 1440 && !strcmp(g_exe_path, "/usr/libexec/backboardd")) {
      static auto* viewer = new DisplayPreview;
      viewer->submit(preview, s, pixels, d);
    }
  }
  unhold(dst);
  unhold(src);
  return ok;
}

}
