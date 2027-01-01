// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <vector>

#include "lock.h"

namespace idroid::trap {

inline Lock g_open_lock;
inline bool g_execing = false;
inline std::vector<int> g_pending_opens;
inline int g_collector_fd = -1;
inline int g_clock_fd = -1;
inline bool g_record_locked = false;

}
