// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "darwin.h"

namespace idroid::trap::sysctl_detail {




template <typename CopyIn, typename CopyOut>
int write_oid_reply(uint64_t oldp, uint64_t oldlenp, const void* oid, uint64_t size,
                    CopyIn&& copy_in, CopyOut&& copy_out) {
  namespace d = idroid::darwin;
  if (!oldlenp) return oldp ? d::EFAULT_ : 0;
  uint64_t cap = 0;
  if (oldp && !copy_in(&cap, oldlenp, sizeof cap)) return d::EFAULT_;
  if (!copy_out(oldlenp, &size, sizeof size)) return d::EFAULT_;
  if (!oldp) return 0;
  if (cap < size) return d::ENOMEM_;
  return copy_out(oldp, oid, static_cast<size_t>(size)) ? 0 : d::EFAULT_;
}


struct Piece {
  const void* data;
  uint64_t size;
};



inline size_t name_pieces(const char* name, Piece* out, size_t cap) {
  size_t count = 0;
  for (const char* c = name;;) {
    const char* dot = c;
    while (*dot && *dot != '.') ++dot;
    if (c != name) {
      if (count == cap) return 0;
      out[count++] = {".", 1};
    }
    if (count == cap) return 0;
    out[count++] = {c, static_cast<uint64_t>(dot - c)};
    if (!*dot) break;
    c = dot + 1;
  }
  if (count == cap) return 0;
  out[count++] = {"", 1};
  return count;
}






template <typename CopyIn, typename CopyOut>
int write_pieces(uint64_t oldp, uint64_t oldlenp, const Piece* pieces, size_t count,
                 CopyIn&& copy_in, CopyOut&& copy_out) {
  namespace d = idroid::darwin;
  uint64_t cap = 0, done = 0;
  if (oldp && oldlenp && !copy_in(&cap, oldlenp, sizeof cap)) return d::EFAULT_;
  int err = 0;
  for (size_t i = 0; i < count; ++i) {
    if (oldp) {
      if (cap - done < pieces[i].size) {
        err = d::ENOMEM_;
        break;
      }
      if (pieces[i].size && !copy_out(oldp + done, pieces[i].data, static_cast<size_t>(pieces[i].size)))
        return d::EFAULT_;
    }
    done += pieces[i].size;
  }
  if (oldlenp && !copy_out(oldlenp, &done, sizeof done)) return d::EFAULT_;
  return err;
}

}
