// SPDX-License-Identifier: GPL-3.0-or-later
#include "cred.h"

namespace idroid::cred {

bool set_ids(Ids& ids, Which which, uint32_t a, uint32_t b, bool privileged) {
  switch (which) {
    case kSet:
      if (!privileged && a != ids.real && a != ids.saved) return false;
      if (privileged) ids.real = ids.eff = ids.saved = a;
      else ids.eff = a;
      return true;
    case kSetEffective:
      if (!privileged && a != ids.real && a != ids.saved) return false;
      ids.eff = a;
      return true;
    case kSetBoth: {


      if (!privileged &&
          ((a != kNone && a != ids.real && a != ids.eff && a != ids.saved) ||
           (b != kNone && b != ids.eff && b != ids.real && b != ids.saved)))
        return false;
      const uint32_t eff = b == kNone ? ids.eff : b;


      if (ids.saved != a && ids.saved != b) ids.saved = eff;
      if (a != kNone) ids.real = a;
      ids.eff = eff;
      return true;
    }
  }
  return false;
}

void exec_setid(Ids& ids, uint32_t file_id, bool setid_bit) {
  if (setid_bit) ids.eff = file_id;
  ids.saved = ids.eff;
}

}
