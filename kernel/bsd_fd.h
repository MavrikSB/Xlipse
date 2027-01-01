// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstddef>
#include <cstdint>

namespace idroid::bsd_fd {

int64_t getdirentries64(int fd, uint8_t* out, size_t cap, int64_t* base, int* err);

struct Listed {
  uint64_t ino;
  uint16_t namlen;
  uint8_t type;
  const char* name;
};

bool listed_at(const uint8_t* block, size_t used, size_t* at, Listed* out);

bool listed_is_dot(const Listed& e);

int reserve(int fd, int64_t length, int64_t* got);

}
