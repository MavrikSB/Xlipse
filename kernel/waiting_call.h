// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <sys/types.h>
#include <cerrno>
#include <cstdint>

#include "pthread_cancel.h"
#include "shm.h"

namespace idroid::trap {

struct Wait {
  int fd;
  int32_t tid = 0;
  Wait* next = nullptr;
  bool ended = false;
  bool out = false;
  bool before = false;
  bool gone = false;
  bool spared = false;
};
enum class Interrupted { ByOther, Gone, GoOn };
void enter_wait(Wait& w) __attribute__((weak));
void leave_wait(Wait& w) __attribute__((weak));
Interrupted interrupted(Wait& w) __attribute__((weak));

class WaitingCall {
 public:
  explicit WaitingCall(int fd) : w_{fd} {
    if (fd < 0 || !enter_wait) return;
    w_.tid = shm::tid();
    enter_wait(w_);
    in_ = true;
  }
  ~WaitingCall() { leave(); }
  bool again(ssize_t r, int gone = EBADF) {
    int error = errno;
    if (r < 0 && error == EINTR && in_) {
      const Interrupted why = interrupted(w_);
      if (why == Interrupted::GoOn) {
        drain();
        return true;
      }
      if (why == Interrupted::Gone) error = gone;
    }
    leave();
    errno = error;
    return false;
  }
  WaitingCall(const WaitingCall&) = delete;
  WaitingCall& operator=(const WaitingCall&) = delete;

 private:
  void leave() {
    if (!in_) return;
    in_ = false;
    leave_wait(w_);
    if (w_.ended || w_.spared) drain();
  }
  static void drain() {
    if (pthread_cancel::g_drain_cancel_signal) pthread_cancel::g_drain_cancel_signal();
  }
  Wait w_;
  bool in_ = false;
};

}
