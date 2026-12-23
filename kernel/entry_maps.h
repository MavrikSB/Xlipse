// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstddef>
#include <cstring>

namespace idroid::memobj {



template <size_t N, typename Read>
bool exclude_mapped_entries(bool (&cand)[N], size_t& remaining, Read read) {
  constexpr char prefix[] = "/.ikernel-shm/mem-";
  constexpr size_t overlap = sizeof prefix - 1 + 10;
  constexpr size_t block = 64 << 10;
  static thread_local char chunk[block + overlap + 1];
  size_t kept = 0;
  for (;;) {
    const auto got = read(chunk + kept, block);
    if (got < 0) {
      if (errno == EINTR) continue;
      return false;
    }
    const size_t n = kept + static_cast<size_t>(got);
    chunk[n] = 0;
    const char* p = chunk;
    while ((p = strstr(p, prefix))) {
      p += sizeof prefix - 1;
      unsigned id;
      const auto result = std::from_chars(p, chunk + n, id);
      if (result.ptr == chunk + n && got) break;
      if (result.ec == std::errc{} && id > 0 && id < N && cand[id]) {
        cand[id] = false;
        if (--remaining == 0) return true;
      }
      p = result.ptr;
    }
    if (!got) return true;

    kept = std::min(n, overlap);
    memmove(chunk, chunk + n - kept, kept);
  }
}

}
