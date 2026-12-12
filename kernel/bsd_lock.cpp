// SPDX-License-Identifier: GPL-3.0-or-later

#include "bsd_lock.h"

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

#include "darwin.h"
#include "proc.h"
#include "vm.h"

namespace idroid::trap {

namespace d = idroid::darwin;

namespace {

template <typename T>
T* gp(uint64_t addr) { return reinterpret_cast<T*>(addr); }

}

Sys do_fcntl_lock(int fd, int cmd, uint64_t arg) {
  struct DFlock { int64_t start, len; int32_t pid; int16_t type, whence; } df;
  if (!vm::range_in_guest(arg, sizeof df)) return Sys::fail(d::EFAULT_);
  memcpy(&df, gp<uint8_t>(arg), sizeof df);
  struct flock64 lf {};
  lf.l_type = df.type == 1 ? F_RDLCK : df.type == 3 ? F_WRLCK : F_UNLCK;
  lf.l_whence = df.whence;
  lf.l_start = df.start;
  lf.l_len = df.len;
  lf.l_pid = 0;
  int lcmd = cmd == 7 ? F_GETLK64 : cmd == 8 ? F_SETLK64 : cmd == 9 ? F_SETLKW64
           : cmd == 90 ? F_OFD_SETLK : cmd == 91 ? F_OFD_SETLKW : F_OFD_GETLK;
  if (cmd == 10 || cmd == 93) {
    struct { int64_t sec, nsec; } to;
    if (!vm::range_in_guest(arg + sizeof df, sizeof to)) return Sys::fail(d::EFAULT_);
    memcpy(&to, gp<uint8_t>(arg + sizeof df), sizeof to);
    int64_t left_ms = to.sec * 1000 + to.nsec / 1000000;
    lcmd = cmd == 10 ? F_SETLK64 : F_OFD_SETLK;
    for (;;) {
      if (fcntl(fd, lcmd, &lf) == 0) return Sys::ok();
      if (errno != EAGAIN && errno != EACCES) return Sys::fail(d::err(errno));
      if (left_ms <= 0) return Sys::fail(d::ETIMEDOUT_);
      usleep(5000);
      left_ms -= 5;
    }
  }
  if (fcntl(fd, lcmd, &lf) != 0) return Sys::fail(d::err(errno));
  if (cmd == 7 || cmd == 92) {
    df.type = lf.l_type == F_RDLCK ? 1 : lf.l_type == F_WRLCK ? 3 : 2;
    df.whence = lf.l_whence;
    df.start = lf.l_start;
    df.len = lf.l_len;
    df.pid = lf.l_pid > 0 ? proc::guest_pid_of(lf.l_pid) : lf.l_pid;
    memcpy(gp<uint8_t>(arg), &df, sizeof df);
  }
  return Sys::ok();
}

}
