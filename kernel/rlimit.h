// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace idroid::rlimit {


inline constexpr uint64_t kInfinity = ~0ull;


enum class SetResult { kOk, kInvalid, kPerm };


int host_resource(unsigned which);



SetResult check_set(uint64_t cur, uint64_t max, uint64_t old_max, bool superuser);

}
