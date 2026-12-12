// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstddef>
#include <cstdint>

namespace idroid::bsd_fd {

int64_t getdirentries64(int fd, uint8_t* out, size_t cap, int64_t* base, int* err);

}
