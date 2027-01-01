// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstdint>
#include <cstring>

#include "proc.h"

namespace idroid {

constexpr uint32_t kPresetProxyPersona = 1001;

inline uint32_t persona_for_receiver(const uint8_t (*info)[348], int n, uint32_t own, uint32_t sent) {
  if (own == sent || own == proc::kNoPersona || own == proc::kSystemPersona) return sent;
  constexpr uint32_t kNoUser = 0xffffffffu;
  bool own_found = false, sent_found = false, may_adopt = false;
  uint32_t own_uid = kNoUser, sent_uid = kNoUser;
  for (int i = 0; i < n; ++i) {
    uint32_t version, id, uid;
    int32_t type;
    memcpy(&version, info[i], 4);
    memcpy(&id, info[i] + 4, 4);
    memcpy(&type, info[i] + 8, 4);
    memcpy(&uid, info[i] + 344, 4);
    if (version < 2 || uid == 0xffffff9bu || (id == kPresetProxyPersona && uid == 0)) uid = kNoUser;
    if (id == own && !own_found) {
      own_found = true;
      may_adopt = type == 4  || type == 6 ;
      own_uid = uid;
    } else if (id == sent && !sent_found) {
      sent_found = true;
      sent_uid = uid;
    }
  }
  return may_adopt && (own_uid == kNoUser || own_uid == sent_uid) ? sent : own;
}

}
