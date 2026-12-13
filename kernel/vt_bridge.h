// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "avc_client.h"
#include "log.h"
#include "vm.h"
#include <algorithm>
#include <limits>

namespace idroid {
extern char g_exe_path[1024];
}

namespace idroid::vt {
struct Frame {
  uint64_t session, width, height, y_stride, uv_stride, y, uv;
  int64_t pts_us;
  uint32_t force, idr;
  uint64_t bytes, sps_len, pps_len;
  uint8_t sps[1024], pps[1024];
};
static_assert(sizeof(Frame) == 2144);

struct Stream {
  uint64_t session = 0, width = 0, height = 0;
  int64_t last_pts = 0;
  bool disabled = false;
  std::vector<uint8_t> sps, pps;

  bool convert(std::span<const uint8_t> annex, Frame& f, std::vector<uint8_t>& packet) {
    packet.clear();
    f.idr = 0;
    const auto* data = annex.data();
    size_t n = annex.size();
    auto start = [&](size_t i) {
      for (i += 2; i < n; ++i) {
        auto* one = static_cast<const uint8_t*>(memchr(data + i, 1, n - i));
        if (!one) break;
        if (!one[-1] && !one[-2]) return size_t(one - data - 2);
        i = one - data;
      }
      return n;
    };
    bool picture = false;
    for (size_t i = start(0); i < n;) {
      size_t first = i + 3;
      i = start(first);
      size_t end = i;
      while (end > first && !data[end-1]) --end;
      if (end <= first || (data[first] & 0x80)) return false;
      unsigned type = data[first] & 31;
      uint32_t size = static_cast<uint32_t>(end - first);
      if (type == 7 || type == 8) {
        if (size > sizeof(f.sps)) return false;
        (type == 7 ? sps : pps).assign(data + first, data + end);
      } else {
        picture |= type == 1 || type == 5;
        f.idr |= type == 5;
        if (packet.size() + 4 + size > avc::kOutput) return false;
        for (int shift = 24; shift >= 0; shift -= 8)
          packet.push_back(static_cast<uint8_t>(size >> shift));
        packet.insert(packet.end(), data + first, data + end);
      }
    }
    if (!picture || sps.empty() || pps.empty()) return false;
    f.bytes = packet.size();
    f.sps_len = sps.size();
    f.pps_len = pps.size();
    memcpy(f.sps, sps.data(), sps.size());
    memcpy(f.pps, pps.data(), pps.size());
    return true;
  }
};

inline int64_t bridge(const uint64_t* a) {
  if (strcmp(g_exe_path, "/usr/libexec/backboardd") && strcmp(g_exe_path, "/usr/libexec/airplayd") &&
      strcmp(g_exe_path, "/usr/sbin/airplayd")) return 1;
  static std::mutex lock;
  static Stream stream;
  static thread_local std::vector<uint8_t> packet;
  if (a[0] == 1) {
    if (packet.empty() || a[2] != packet.size() || !vm::range_in_guest(a[1], a[2])) return 1;
    memcpy(reinterpret_cast<void*>(a[1]), packet.data(), packet.size());
    packet.clear();
    return 0;
  }
  std::lock_guard guard(lock);
  if (a[0] == 2) {
    if (a[1] == stream.session && !stream.disabled) {
      logf("vt: CoreMedia assembly failed at stage %llu", (unsigned long long)a[2]);
      stream.disabled = true;
    }
    packet.clear();
    return 0;
  }
  if (a[0] || a[2] != sizeof(Frame) || !vm::range_in_guest(a[1], sizeof(Frame))) return 1;
  Frame f{};
  auto* guest = reinterpret_cast<Frame*>(a[1]);
  memcpy(&f, guest, offsetof(Frame, idr));
  if (!f.session || f.width > 4096 || f.height > 2160 || !avc::valid(f.width, f.height) ||
      f.y_stride < f.width || f.uv_stride < f.width || f.y_stride > 65536 || f.uv_stride > 65536 ||
      !vm::range_in_guest(f.y, f.y_stride * f.height) ||
      !vm::range_in_guest(f.uv, f.uv_stride * (f.height / 2))) return 1;
  bool first = stream.session != f.session || stream.width != f.width || stream.height != f.height;
  if (first) {
    logf("vt: %s requesting AVC %ux%u", g_exe_path, unsigned(f.width), unsigned(f.height));
    stream.session = f.session;
    stream.width = f.width;
    stream.height = f.height;
    stream.disabled = false;
    stream.sps.clear();
    stream.pps.clear();
  }
  if (stream.disabled) return 1;
  auto fail = [&](const char* stage) {
    logf("vt: %s failed, using software for this session", stage);
    stream.disabled = true;
    packet.clear();
    return 1;
  };
  if (stream.last_pts == std::numeric_limits<int64_t>::max()) return fail("timestamp");
  stream.last_pts = std::max(f.pts_us, stream.last_pts + 1);
  bool converted = false;
  if (!avc::with_encoded(f.width, f.height, reinterpret_cast<const uint8_t*>(f.y), f.y_stride,
                         reinterpret_cast<const uint8_t*>(f.uv), f.uv_stride, stream.last_pts,
                         first || f.force, [&](std::span<const uint8_t> annex) {
                           converted = stream.convert(annex, f, packet);
                         })) return fail("MediaCodec");
  if (!converted || (first && !f.idr)) return fail("access unit");
  memcpy(guest, &f, sizeof(f));
  if (first) logf("vt: initial AVC IDR %u bytes, SPS %u PPS %u",
                  unsigned(f.bytes), unsigned(f.sps_len), unsigned(f.pps_len));
  return 0;
}
}
