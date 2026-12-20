// SPDX-License-Identifier: GPL-3.0-or-later




#include <algorithm>
#include <cstdio>
#include <vector>

#include "../../kernel/panel_reader.h"

using namespace idroid::hostlink;

int main() {
  std::vector<uint8_t> stream;
  std::vector<size_t> sizes;

  struct Record {
    uint32_t magic;
    size_t size;
  };
  static constexpr Record kRecords[] = {
      {0x4d544449u, 20},
      {0x43544449u, 20},
      {0x4e534449u, 20},
      {0x4d444449u, 48},
      {0x4d434449u, 80},
      {0x50544449u, 20},
      {0x524d4449u, 32},
      {0x50474449u, 32},
      {0x54474449u, 24},
      {0x53474449u, 20},
      {0x424b4449u, 188},
      {0x444d4449u, 188},
      {0x44474449u, 188},
  };
  for (int i = 0; i < 16; ++i) {
    for (const Record& record : kRecords) {
      const uint32_t magic = record.magic;
      size_t pos = stream.size();
      sizes.push_back(record.size);
      stream.resize(pos + sizes.back());
      memcpy(stream.data() + pos, &magic, 4);
      for (size_t j = pos + 4; j < stream.size(); ++j) stream[j] = static_cast<uint8_t>(j);
    }
  }
  for (size_t chunk = 1; chunk <= 513; ++chunk) {
    PanelReader reader;
    size_t sent = 0, seen = 0;
    bool interrupt = true;
    auto read = [&](uint8_t* dst, size_t cap) -> int {
      interrupt = !interrupt;
      if (!interrupt) {
        errno = EINTR;
        return -1;
      }
      size_t n = std::min({chunk, cap, stream.size() - sent});
      memcpy(dst, stream.data() + sent, n);
      sent += n;
      return static_cast<int>(n);
    };
    for (size_t size : sizes) {
      const uint8_t* pkt = reader.next(read);
      if (!pkt || memcmp(pkt, stream.data() + seen, size)) return 1;
      seen += size;
    }
    if (reader.next(read)) return 1;
  }


  for (int tail = 0; tail < 48; ++tail) {
    PanelReader reader;
    int calls = 0;
    auto read = [&](uint8_t* dst, size_t cap) {
      if (++calls > 1 || cap < 60u + tail) return 0;
      memcpy(dst, stream.data(), 60 + tail);
      return 60 + tail;
    };
    for (int i = 0; i < 3; ++i)
      if (!reader.next(read) || calls != 1) return 1;
    if (reader.next(read) || calls != 2) return 1;
  }

  constexpr size_t kPrefix = 20 + 20 + 20 + 48;
  for (int tail = 0; tail < 80; ++tail) {
    PanelReader reader;
    int calls = 0;
    auto read = [&](uint8_t* dst, size_t cap) {
      if (++calls > 1 || cap < kPrefix + static_cast<size_t>(tail)) return 0;
      memcpy(dst, stream.data(), kPrefix + static_cast<size_t>(tail));
      return static_cast<int>(kPrefix + static_cast<size_t>(tail));
    };
    for (int i = 0; i < 4; ++i)
      if (!reader.next(read) || calls != 1) return 1;
    if (reader.next(read) || calls != 2) return 1;
  }

  {
    PanelReader reader;
    int calls = 0;
    auto read = [&](uint8_t* dst, size_t cap) {
      if (++calls > 1 || cap < kPrefix + 80) return 0;
      memcpy(dst, stream.data(), kPrefix + 80);
      return static_cast<int>(kPrefix + 80);
    };
    for (int i = 0; i < 5; ++i)
      if (!reader.next(read) || calls != 1) return 1;
  }
  puts("panelreadtest: all ok");
  return 0;
}
