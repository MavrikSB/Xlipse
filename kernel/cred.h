// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstdint>

namespace idroid::cred {

inline constexpr uint32_t kNone = 0xffffffffu;

struct Ids {
  uint32_t real, eff, saved;
};

enum Which : int { kSet, kSetEffective, kSetBoth };

bool set_ids(Ids& ids, Which which, uint32_t a, uint32_t b, bool privileged);

void exec_setid(Ids& ids, uint32_t file_id, bool setid_bit);

inline constexpr uint32_t kSpawnCredUid = 0x00010000u;
inline constexpr uint32_t kSpawnCredGid = 0x00020000u;
inline constexpr uint32_t kSpawnCredGroups = 0x00040000u;
inline constexpr uint32_t kSpawnCredLogin = 0x00080000u;
inline constexpr uint32_t kMaxGroups = 16;

struct SpawnPosixCred {
  uint32_t flags;
  uint32_t uid;
  uint32_t gid;
  uint32_t ngroups;
  uint32_t groups[kMaxGroups];
  uint32_t gmuid;
  char login[256];
};
static_assert(sizeof(SpawnPosixCred) == 340);

inline uint32_t dedup_groups(const uint32_t* gids, uint32_t n, uint32_t out[kMaxGroups]) {
  uint32_t k = 0;
  for (uint32_t i = 0; i < n && i < kMaxGroups; ++i) {
    bool dup = false;
    for (uint32_t j = 0; j < k; ++j) dup |= out[j] == gids[i];
    if (!dup) out[k++] = gids[i];
  }
  for (uint32_t i = k; i < kMaxGroups; ++i) out[i] = 0;
  return k;
}

inline bool valid_spawn_cred(const SpawnPosixCred& info) {
  return !(info.flags & kSpawnCredGroups) || info.ngroups <= kMaxGroups;
}

inline void change_egid_groups(uint32_t groups[kMaxGroups], uint32_t n, uint32_t new_egid) {
  if (n == 0 || groups[0] == new_egid) return;
  for (uint32_t i = 1; i < n && i < kMaxGroups; ++i) {
    if (groups[i] == new_egid) {
      groups[i] = groups[0];
      groups[0] = new_egid;
      return;
    }
  }
  groups[0] = new_egid;
}

}
