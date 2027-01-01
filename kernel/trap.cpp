// SPDX-License-Identifier: GPL-3.0-or-later

#include "trap.h"

#include <atomic>
#include <signal.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>

#include "commpage.h"
#include "darwin.h"
#include "gen/trap_names.inc"
#include "launch_boost.h"
#include "start_boost.h"
#include "log.h"
#include "pthread_cancel.h"
#include "signals.h"
#include "proc.h"
#include "vm.h"

namespace idroid::trap {
namespace {

void log_frames(int tid, const ucontext_t* uc) {
  char buf[1024];
  constexpr int kCap = static_cast<int>(sizeof buf) - 1;
  int n = snprintf(buf, sizeof buf, "[%d]   from %#llx lr %#llx", tid, (unsigned long long)uc->uc_mcontext.pc,
                   (unsigned long long)uc->uc_mcontext.regs[30]);
  if (n < 0) n = 0;
  else if (n > kCap) n = kCap;
  uint64_t fp = uc->uc_mcontext.regs[29];
  for (int i = 0; i < 24 && !(fp & 7) && vm::range_in_guest(fp, 16); ++i) {
    uint64_t f[2];
    if (!copy_in(f, fp, sizeof f)) break;
    if (f[1] == 0) break;
    int wrote = snprintf(buf + n, sizeof buf - n, " %#llx", (unsigned long long)(f[1] & 0xffffffffffull));
    if (wrote < 0) break;
    n = wrote >= kCap - n ? kCap : n + wrote;
    if (n >= kCap - 24 || f[0] <= fp) break;
    fp = f[0];
  }
  logf("%s", buf);
}

}

const char* bsd_name(int n) {
  if (n >= 0 && n < static_cast<int>(sizeof gen::kBsd / sizeof gen::kBsd[0]) && gen::kBsd[n].name)
    return gen::kBsd[n].name;
  return "?";
}
const char* mach_name(int n) {
  if (n >= 0 && n < static_cast<int>(sizeof gen::kMach / sizeof gen::kMach[0]) && gen::kMach[n].name)
    return gen::kMach[n].name;
  return "?";
}

struct CancelableBsdTable {
  static constexpr int kMax = 576;
  uint64_t bits[kMax / 64] = {};
  constexpr CancelableBsdTable() {
    constexpr int kCalls[] = {
        gen::B_read,      gen::B_write,     gen::B_open,        gen::B_close,
        gen::B_wait4,     gen::B_recvmsg,   gen::B_sendmsg,     gen::B_recvfrom,
        gen::B_accept,    gen::B_msync,     gen::B_fcntl,       gen::B_select,
        gen::B_fsync,     gen::B_connect,   gen::B_sigsuspend,  gen::B_readv,
        gen::B_writev,    gen::B_sendto,    gen::B_pread,       gen::B_pwrite,
        gen::B_waitid,    gen::B_fdatasync, gen::B_poll,        gen::B_msgsnd,
        gen::B_msgrcv,    gen::B_sem_wait,  gen::B_aio_suspend, gen::B___sigwait,
        gen::B_pselect,   gen::B_connectx,  gen::B_openat,      gen::B_preadv,
        gen::B_pwritev,
    };
    for (int n : kCalls) bits[n / 64] |= 1ull << (n % 64);
  }
  constexpr bool test(int n) const {
    return static_cast<unsigned>(n) < static_cast<unsigned>(kMax) &&
           ((bits[n / 64] >> (n % 64)) & 1ull) != 0;
  }
};
static constexpr CancelableBsdTable kCancelableBsd{};

static bool is_cancelable_bsd(int n, uint64_t a0) {
  if (__builtin_expect(kCancelableBsd.test(n), 0)) return true;
  if (__builtin_expect(n == gen::B_ulock_wait || n == gen::B_ulock_wait2, 0)) {
    return (static_cast<uint32_t>(a0) & pthread_cancel::kUlfWaitCancelPoint) != 0;
  }
  return false;
}

static void call(ucontext_t* uc) {
  probe_tick();
  Ctx c{uc, current_thread()};
  if (c.th && (c.th->traps++ & 15) == 0) {
    commpage::quiescent_tick();
  }
  start_boost::on_trap();
  if (__builtin_expect(launch_boost::active(), 0)) launch_boost::tick();
  uint64_t* x = c.x();
  uint64_t num = x[16];
  constexpr int32_t kArmAbsTime = -3, kArmContTime = -4;
  if (static_cast<int32_t>(num) == kArmAbsTime || static_cast<int32_t>(num) == kArmContTime) {
    x[0] = commpage::absolute_time();
    return;
  }
  if (num == 0x80000000ull) {
    switch (static_cast<uint32_t>(x[3])) {
      case 2:
        if (c.th) c.th->tsd = x[0];
        x[18] = x[0];
        break;
      case 3:
        x[0] = c.th ? c.th->tsd : x[18];
        break;
      default:
        ILOG(kMissing, "platform call %llu", (unsigned long long)x[3]);
        break;
    }
    return;
  }
  if (static_cast<int64_t>(num) < 0) {
    int n = static_cast<int>(-static_cast<int64_t>(num));
    uint64_t a[9];
    for (int i = 0; i < 9; ++i) a[i] = x[i];
    ILOG(kEnter, "[%d] > mach %s(%#llx, %#llx, %#llx, %#llx, %#llx, %#llx)", c.th ? c.th->host_tid : 0, mach_name(n),
         (unsigned long long)x[0], (unsigned long long)x[1], (unsigned long long)x[2],
         (unsigned long long)x[3], (unsigned long long)x[4], (unsigned long long)x[5]);
    if (log_on(Log::kTrap) && log_on(Log::kCaller)) log_frames(c.th ? c.th->host_tid : 0, uc);
    uint64_t kr = mach(c, n, a);
    ILOG(kTrap, "[%d] mach %s(%#llx, %#llx, %#llx, %#llx) = %#llx", c.th ? c.th->host_tid : 0,
         mach_name(n), (unsigned long long)a[0], (unsigned long long)a[1],
         (unsigned long long)a[2], (unsigned long long)a[3], (unsigned long long)kr);
    x[0] = kr;
    return;
  }
  int n = static_cast<int>(num);
  const uint64_t orig_x0 = x[0];
  const uint64_t orig_x16 = x[16];
  const uint64_t orig_pstate = uc->uc_mcontext.pstate;
  uint64_t a[9];
  if (n == 0) {
    n = static_cast<int>(x[0]);
    for (int i = 0; i < 8; ++i) a[i] = x[i + 1];
    a[8] = 0;
  } else {
    for (int i = 0; i < 9; ++i) a[i] = x[i];
  }
  ILOG(kEnter, "[%d] > %s(%#llx, %#llx, %#llx, %#llx)", c.th ? c.th->host_tid : 0, bsd_name(n),
       (unsigned long long)a[0], (unsigned long long)a[1], (unsigned long long)a[2], (unsigned long long)a[3]);
  if (log_on(Log::kTrap) && log_on(Log::kCaller)) log_frames(c.th ? c.th->host_tid : 0, uc);
  if (__builtin_expect(n == gen::B_sigreturn, 0)) {
    int err = 0;
    if (guest_sigreturn(c.th, uc, a[0], static_cast<int>(a[1]), &err)) {
      ILOG(kTrap, "[%d] sigreturn(%#llx, %#llx) -> pc %#llx", c.th ? c.th->host_tid : 0,
           (unsigned long long)a[0], (unsigned long long)a[1],
           (unsigned long long)uc->uc_mcontext.pc);
      return;
    }
    constexpr uint64_t kCarry = 1ull << 29;
    if (err) {
      x[0] = static_cast<uint64_t>(err);
      uc->uc_mcontext.pstate |= kCarry;
    } else {
      x[0] = 0;
      x[1] = 0;
      uc->uc_mcontext.pstate &= ~kCarry;
    }
    return;
  }
  const bool cancelable = c.th != nullptr && is_cancelable_bsd(n, a[0]);
  Sys r;
  if (__builtin_expect(cancelable, 0)) {
    pthread_cancel::CancelPointGuard cancel_guard(&c.th->cancel_flags);
    r = cancel_guard.should_cancel_now() ? Sys::fail(darwin::EINTR_) : bsd(c, n, a);
  } else {
    r = bsd(c, n, a);
  }
  ILOG(kTrap, "[%d] %s(%#llx, %#llx, %#llx, %#llx) = %s%#llx", c.th ? c.th->host_tid : 0,
       bsd_name(n), (unsigned long long)a[0], (unsigned long long)a[1], (unsigned long long)a[2],
       (unsigned long long)a[3], r.err ? "errno " : "",
       (unsigned long long)(r.err ? static_cast<uint64_t>(r.err) : r.v0));
  constexpr uint64_t kCarry = 1ull << 29;
  if (__builtin_expect(r.err != 0, 0)) {
    if (__builtin_expect(r.err == darwin::EINTR_ && c.th != nullptr &&
                         !(cancelable && pthread_cancel::should_cancel_atomic(&c.th->cancel_flags)),
                         0)) {
      switch (n) {
        case gen::B_read: case gen::B_read_nocancel:
        case gen::B_write: case gen::B_write_nocancel:
        case gen::B_pread: case gen::B_pread_nocancel:
        case gen::B_pwrite: case gen::B_pwrite_nocancel:
        case gen::B_readv: case gen::B_readv_nocancel:
        case gen::B_writev: case gen::B_writev_nocancel:
        case gen::B_wait4: case gen::B_wait4_nocancel:
        case gen::B_waitid: case gen::B_waitid_nocancel:
        case gen::B_accept: case gen::B_accept_nocancel:
        case gen::B_recvfrom: case gen::B_recvfrom_nocancel:
        case gen::B_recvmsg: case gen::B_recvmsg_nocancel:
        case gen::B_sendto: case gen::B_sendto_nocancel:
        case gen::B_sendmsg: case gen::B_sendmsg_nocancel:
        case gen::B_flock:
          c.th->restart_pc = uc->uc_mcontext.pc - 4;
          c.th->restart_x0 = orig_x0;
          c.th->restart_x16 = orig_x16;
          c.th->restart_pstate = orig_pstate;
          c.th->can_restart = 1;
          break;
        default:
          break;
      }
    }
    x[0] = static_cast<uint64_t>(r.err);
    uc->uc_mcontext.pstate |= kCarry;
  } else {
    x[0] = r.v0;
    x[1] = r.v1;
    uc->uc_mcontext.pstate &= ~kCarry;
  }
}

void dispatch(ucontext_t* uc) {
  proc::stay_if_ending();
  call(uc);
  proc::stay_if_ending();
}

void guest_crashed(int sig) {
  logf("ikernel: guest process ends on signal %d", sig);
  proc::on_exit(proc::linux_signal_to_darwin(sig));
  sigset_t unblock;
  sigemptyset(&unblock);
  sigaddset(&unblock, sig);
  sigprocmask(SIG_UNBLOCK, &unblock, nullptr);
  signal(sig, SIG_DFL);
  raise(sig);
  _exit(128 + sig);
}

}
