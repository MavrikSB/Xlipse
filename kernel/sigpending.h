// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <signal.h>

#include <cstdint>

namespace idroid {

template <class LinuxOf>
uint32_t sigpending_set(uint32_t thread_soft, uint32_t process_soft, const sigset_t& host,
                        uint32_t blocked, LinuxOf linux_of) {
  uint32_t pending = thread_soft | process_soft;
  for (int dsig = 1; dsig <= 31; ++dsig) {
    const int lsig = linux_of(dsig);
    if (lsig > 0 && sigismember(&host, lsig) == 1) pending |= 1u << (dsig - 1);
  }
  return pending & blocked;
}

}
