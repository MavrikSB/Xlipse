// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstdint>

#include "trap.h"

namespace idroid::trap {

Sys do_fcntl_lock(int fd, int cmd, uint64_t arg);

}
