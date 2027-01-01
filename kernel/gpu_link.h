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

  kSwap = 15,
  kShown = 16,

  kFrameThread = 17,

  kSurfacePoll = 18,
  kSurfaceClientGone = 19,
  kSurfacePublish = 20,
  kMethodNoReply = 21,
  kAttachShmRpc = 22,
  kAttachShmRpcWatch = 23,
  kDisplayColor = 24,
  kSurfacePlaneLayout = 25,
};
inline constexpr uint64_t kOpenOneWay = 1u;
inline constexpr uint64_t kOpenShmRpc = 2u;
inline constexpr uint64_t kOpenShmRpcWatch = 4u;
inline constexpr uint64_t kPresentHidden = 2u;
inline constexpr uint64_t kPresentPaceHidden = 1u;
inline constexpr uint64_t kSurfaceBlockDefer = 2u;
inline constexpr unsigned kSurfacePolling = 1u;
inline constexpr unsigned kTimeline = 1u, kTransit = 2u;
inline constexpr unsigned kShownMax = (kScalars - 1) / 3;
inline constexpr unsigned shown_stride(unsigned feedback) {
  return (feedback & kTransit) ? 5 : (feedback & kTimeline) ? 4 : 3;
}

struct Shown {
  uint32_t swap;
  uint64_t glass_ns, lead_ns;
  uint64_t budget = 0;
  uint64_t delivery = 0;
};

enum class SwapResult : uint64_t {
  Separate,
  WaitFailed,
  Panel,
  Held,
  Copied,
  Released,
  Unconfirmed,
};

inline SwapResult swap_reply(bool answered, uint64_t out) {
  if (!answered || !out || out > static_cast<uint64_t>(SwapResult::Released))
    return SwapResult::Unconfirmed;
  return static_cast<SwapResult>(out);
}

template <class Wait, class Present, class Signal>
SwapResult run_swap(Wait wait, Present present, Signal signal) {
  if (!wait()) return SwapResult::WaitFailed;
  uint64_t copied = 0;
  if (!present(&copied)) return SwapResult::Panel;
  if (!copied) return SwapResult::Held;
  return signal() ? SwapResult::Released : SwapResult::Copied;
}

template <class Ask>
int32_t ask_swap(Ask ask, int32_t refused, bool* plain) {
  if (*plain) return ask(false);
  const int32_t result = ask(true);
  if (result != refused) return result;
  const int32_t again = ask(false);
  if (again != refused) *plain = true;
  return again;
}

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

inline int read_shown(const Reply& rp, Shown* out, int max) {
  const uint64_t count = rp.out[0];
  if (!count) return 0;
  if (count > kShownMax || !rp.scalars_out || rp.scalars_out > kScalars) return -1;
  const unsigned stride = (rp.scalars_out - 1) / count;
  if (stride < 3 || stride > 5 || rp.scalars_out != 1 + stride * count) return -1;
  int n = 0;
  for (; n < max && n < static_cast<int>(count); ++n) {
    const auto* row = &rp.out[1 + stride * n];
    out[n] = {static_cast<uint32_t>(row[0]), row[1], row[2], stride >= 4 ? row[3] : 0,
              stride == 5 ? row[4] : 0};
  }
  return n;
}

}
