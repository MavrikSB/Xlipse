// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <sys/uio.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdint>

#include "vm.h"

namespace idroid::cache_warm {

constexpr int kMaxPages = 1024;
constexpr int kMinPages = 32;
constexpr uint32_t kPrograms = 4;
constexpr uint64_t kRunBytes = 64 * 1024;

struct Pages {
  std::atomic<uint32_t> programs;
  int count;
  iovec at[kMaxPages];
};

template <class Read>
bool present(Read& read, uint64_t at) {
  uint64_t entry = 0;
  return read(at, 1, &entry) && entry >> 63;
}

template <class Read>
void learn(Pages& p, const vm::Range* ranges, int nranges, uint64_t host_page, Read read) {
  const uint32_t seen = p.programs.load(std::memory_order_relaxed);
  if (seen >= kPrograms) return;
  if (seen == 0) {
    static uint64_t entries[4096];
    const uint64_t step = std::size(entries) * host_page;
    p.count = 0;
    for (int i = 0; i < nranges; ++i) {
      for (uint64_t at = ranges[i].lo; at < ranges[i].hi; at += step) {
        const size_t n = static_cast<size_t>(std::min(step, ranges[i].hi - at) / host_page);
        if (!read(at, n, entries)) return;
        for (size_t k = 0; k < n;) {
          if (!(entries[k] >> 63)) {
            ++k;
            continue;
          }
          if (p.count == kMaxPages) return;
          const uint64_t page = at + k * host_page;
          p.at[p.count++] = {reinterpret_cast<void*>(page), 1};
          k = static_cast<size_t>(((page | (kRunBytes - 1)) + 1 - at) / host_page);
        }
      }
    }
  } else {
    int kept = 0;
    for (int i = 0; i < p.count; ++i)
      if (present(read, reinterpret_cast<uint64_t>(p.at[i].iov_base))) p.at[kept++] = p.at[i];
    p.count = kept;
  }
  p.programs.store(seen + 1, std::memory_order_release);
}

inline bool ready(const Pages& p) {
  return p.programs.load(std::memory_order_acquire) >= kPrograms && p.count >= kMinPages;
}

inline bool warm(const Pages& p, pid_t child) {
  char bytes[kMaxPages];
  const int n = p.count;
  for (int i = 0; i < n;) {
    const iovec local{bytes, static_cast<size_t>(n - i)};
    const ssize_t got = process_vm_readv(child, &local, 1, p.at + i, static_cast<unsigned long>(n - i), 0);
    if (got < 0 && errno != EFAULT) return errno == ESRCH;
    i += static_cast<int>(std::max<ssize_t>(got, 0)) + 1;
  }
  return true;
}

}
