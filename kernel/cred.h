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

}
