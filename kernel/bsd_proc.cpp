// SPDX-License-Identifier: GPL-3.0-or-later

#include <unistd.h>

#include <cstring>
#include <ctime>

#include "darwin.h"
#include "loader.h"
#include "log.h"
#include "trap.h"
#include "proc.h"

namespace idroid {
extern char g_exe_path[1024];
}

namespace idroid::trap {
namespace {

namespace d = idroid::darwin;

const char* exe_name(const char* path) {
  const char* s = strrchr(path, '/');
  return s ? s + 1 : path;
}

time_t g_start = time(nullptr);

Sys copy_out(uint64_t buf, uint64_t cap, const void* src, size_t len) {
  if (cap < len) return Sys::fail(d::ENOMEM_);
  memcpy(reinterpret_cast<void*>(buf), src, len);
  return Sys::ok(len);
}

}

Sys proc_info(Ctx&, const uint64_t* a);
Sys proc_info_extended_id(Ctx& c, const uint64_t* a) {
  uint32_t flags = static_cast<uint32_t>(a[3]);
  if ((flags & 3) == 3) return Sys::fail(d::EINVAL_);
  if (static_cast<int>(a[0]) == 2) {
    int32_t pid = static_cast<int32_t>(a[1]) ? static_cast<int32_t>(a[1]) : proc::self_pid();
    if (((flags & 1) && a[4] != 1) || ((flags & 2) && a[4] != static_cast<uint64_t>(pid))) return Sys::fail(d::ESRCH_);
  }
  const uint64_t b[6] = {a[0], a[1], a[2], a[5], a[6], a[7]};
  return proc_info(c, b);
}

Sys proc_info(Ctx&, const uint64_t* a) {
  int call = static_cast<int>(a[0]);
  int pid = static_cast<int>(a[1]);
  int flavor = static_cast<int>(a[2]);
  uint64_t buf = a[4], cap = a[5];
  int self = proc::self_pid();
  int32_t target_ppid = 0;
  char target_path[512] = {};
  if (call == 2) {
    int32_t t = pid ? pid : self;
    if (!proc::path_of(t, target_path, sizeof target_path)) return Sys::fail(d::ESRCH_);
    target_ppid = proc::ppid_of(t);
    self = t;
    pid = t;
  }
  switch (call) {
    case 1: {
      if (!buf) return Sys::ok(4 * 64);
      int32_t p = self;
      return copy_out(buf, cap, &p, 4);
    }
    case 2: {
      if (pid != self && pid != 0) return Sys::fail(d::ESRCH_);
      proc::Cred cr{};
      proc::cred_of_pid(pid, &cr);
      switch (flavor) {
        case 3: {
          uint8_t b[136] = {};
          uint32_t v[12] = {0x10 , 2 , 0, static_cast<uint32_t>(self),
                            static_cast<uint32_t>(target_ppid), cr.euid, cr.egid, cr.ruid, cr.rgid, cr.svuid,
                            cr.svgid};
          memcpy(b, v, 48);
          strncpy(reinterpret_cast<char*>(b + 48), exe_name(target_path), 16);
          strncpy(reinterpret_cast<char*>(b + 64), exe_name(target_path), 32);
          uint32_t pgid = static_cast<uint32_t>(self);
          memcpy(b + 100, &pgid, 4);
          uint64_t start = static_cast<uint64_t>(g_start);
          memcpy(b + 120, &start, 8);
          return copy_out(buf, cap, b, sizeof b);
        }
        case 13: {
          uint8_t b[64] = {};
          uint32_t v[4] = {static_cast<uint32_t>(self), static_cast<uint32_t>(target_ppid),
                           static_cast<uint32_t>(self), 2};
          memcpy(b, v, 16);
          strncpy(reinterpret_cast<char*>(b + 16), exe_name(target_path), 16);
          uint32_t tail[7] = {0x10 , cr.euid, cr.egid, cr.ruid, cr.rgid, cr.svuid, cr.svgid};
          memcpy(b + 32, tail, sizeof tail);
          return copy_out(buf, cap, b, sizeof b);
        }
        case 11: {
          size_t len = strlen(target_path) + 1;
          if (cap < len) return Sys::fail(d::ENOMEM_);
          memcpy(reinterpret_cast<void*>(buf), target_path, len);
          return Sys::ok(0);
        }
        case 18: {
          uint8_t b[192] = {};
          uint32_t v[11] = {0x10, 2, 0, static_cast<uint32_t>(self), static_cast<uint32_t>(target_ppid),
                            cr.euid, cr.egid, cr.ruid, cr.rgid, cr.svuid, cr.svgid};
          memcpy(b, v, 44);
          strncpy(reinterpret_cast<char*>(b + 48), exe_name(target_path), 16);
          strncpy(reinterpret_cast<char*>(b + 64), exe_name(target_path), 32);
          uint64_t start = static_cast<uint64_t>(g_start), uniq = static_cast<uint64_t>(self);
          memcpy(b + 120, &start, 8);
          memcpy(b + 136 + 16, &uniq, 8);
          return copy_out(buf, cap, b, sizeof b);
        }
        case 17: {
          uint8_t b[56] = {};
          uint64_t uniq = static_cast<uint64_t>(self), puniq = 1;
          memcpy(b + 16, &uniq, 8);
          memcpy(b + 24, &puniq, 8);
          int32_t idv = 1;
          memcpy(b + 32, &idv, 4);
          return copy_out(buf, cap, b, sizeof b);
        }
        case 4: {
          uint8_t b[96] = {};
          uint64_t vsz = 1ull << 32, rsz = 64ull << 20;
          memcpy(b, &vsz, 8);
          memcpy(b + 8, &rsz, 8);
          return copy_out(buf, cap, b, sizeof b);
        }
        case 30: {
          uint32_t platform = loader::g_platform;
          return copy_out(buf, cap, &platform, 4);
        }
        case 20: {
          uint64_t b[5] = {1, 2, 0, 0, 0};
          return copy_out(buf, cap, b, sizeof b);
        }
        default:
          if (flavor == 24 || flavor == 25) return Sys::fail(d::ESRCH_);
          ILOG(kMissing, "proc_info pidinfo flavor %d", flavor);
          return Sys::fail(d::ENOTSUP_);
      }
    }
    case 9: {
      static const uint32_t kSizes[7] = {96, 144, 160, 248, 296, 304, 464};
      if (flavor < 0 || flavor > 6) return Sys::fail(d::EINVAL_);
      if (!proc::path_of(pid, nullptr, 0)) return Sys::fail(d::ESRCH_);
      memset(reinterpret_cast<void*>(buf), 0, kSizes[flavor]);
      return Sys::ok();
    }
    case 5:
    case 8:
    case 0xf:
    case 0xe:
      return Sys::ok();
    default:
      ILOG(kMissing, "proc_info call %d flavor %d", call, flavor);
      return Sys::fail(d::ENOTSUP_);
  }
}

}
