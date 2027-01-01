// SPDX-License-Identifier: GPL-3.0-or-later

#include "bsd_aio.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <climits>
#include <cstring>
#include <span>

#include "darwin.h"
#include "pthread_cancel.h"
#include "shm.h"
#include "signals.h"
#include "gen/trap_names.inc"

namespace idroid::bsd_aio {
namespace {

using namespace idroid::gen;
namespace d = idroid::darwin;
using trap::Sys;

constexpr size_t kMaxEntries = 256;
constexpr int kDarwinNSig = 32;
constexpr int kDarwinSigKill = 9;
constexpr int kDarwinSigStop = 17;

enum class Kind : uint8_t { kRead, kWrite, kFsync, kDsync };

struct Entry {
  bool used;
  bool done;
  int fd;
  int err;
  int64_t ret;
  uint64_t uaiocbp;
  uint64_t gen;
  uint64_t dev;
  uint64_t ino;
};

struct FdMeta {
  int fl;
  uint64_t dev;
  uint64_t ino;
};

shm::Lock g_lock;
Entry g_entries[kMaxEntries];
size_t g_entry_end;
std::span<Entry> entries() { return {g_entries, g_entry_end}; }
uint64_t g_next_gen = 1;
std::atomic<uint32_t> g_seq{0};

int64_t now_ns() {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<int64_t>(ts.tv_sec) * 1000000000ll + ts.tv_nsec;
}

int validate_sigevent(const DarwinSigevent& ev) {
  if (ev.notify == kSigevNone) return 0;
  if (ev.notify == kSigevSignal) {
    if (ev.signo <= 0 || ev.signo >= kDarwinNSig ||
        ev.signo == kDarwinSigKill || ev.signo == kDarwinSigStop) {
      return d::EINVAL_;
    }
    return 0;
  }
  return d::EINVAL_;
}

int validate_fd(int fd, Kind kind, const Ops& ops, FdMeta* meta_out) {
  if (fd < 0 || fd == ops.log_fd) return d::EBADF_;
  int fl = fcntl(fd, F_GETFL);
  if (fl < 0) return d::EBADF_;
  int acc = fl & O_ACCMODE;
  if (kind == Kind::kRead) {
    if (acc == O_WRONLY) return d::EBADF_;
  } else {
    if (acc == O_RDONLY) return d::EBADF_;
  }
  struct stat st;
  if (fstat(fd, &st) != 0) return d::err(errno);
  if (S_ISFIFO(st.st_mode) || S_ISSOCK(st.st_mode)) return d::ESPIPE_;
  if (!S_ISREG(st.st_mode) && !S_ISBLK(st.st_mode)) {
    if (lseek(fd, 0, SEEK_CUR) < 0 && errno == ESPIPE) return d::ESPIPE_;
  }
  if (meta_out) {
    meta_out->fl = fl;
    meta_out->dev = static_cast<uint64_t>(st.st_dev);
    meta_out->ino = static_cast<uint64_t>(st.st_ino);
  }
  return 0;
}

int validate_request(const DarwinAiocb& cb, Kind kind, const Ops& ops, FdMeta* meta_out) {
  if (kind == Kind::kRead || kind == Kind::kWrite) {
    if (cb.offset < 0 || cb.nbytes > static_cast<uint64_t>(INT32_MAX) || cb.buf == 0) {
      return d::EINVAL_;
    }
  }
  if (int e = validate_sigevent(cb.sigevent)) return e;
  return validate_fd(cb.fildes, kind, ops, meta_out);
}

int reserve_slot(uint64_t uaiocbp, int fd, const FdMeta& meta, uint64_t* gen_out) {
  shm::Hold h(g_lock);
  int free_idx = -1;
  for (size_t i = 0; i < g_entry_end; ++i) {
    if (g_entries[i].used) {
      if (g_entries[i].uaiocbp == uaiocbp) return -1;
    } else if (free_idx < 0) {
      free_idx = static_cast<int>(i);
    }
  }
  if (free_idx < 0) {
    if (g_entry_end == kMaxEntries) return -1;
    free_idx = static_cast<int>(g_entry_end++);
  }
  uint64_t gen = g_next_gen++;
  g_entries[free_idx] = {true, false, fd, d::EINPROGRESS_, -1, uaiocbp, gen, meta.dev, meta.ino};
  *gen_out = gen;
  return free_idx;
}

void complete_slot(int slot, uint64_t gen, int err, int64_t ret) {
  {
    shm::Hold h(g_lock);
    if (slot >= 0 && static_cast<size_t>(slot) < kMaxEntries &&
        g_entries[slot].used && g_entries[slot].gen == gen) {
      g_entries[slot].err = err;
      g_entries[slot].ret = ret;
      g_entries[slot].done = true;
      g_seq.fetch_add(1, std::memory_order_release);
    }
  }
  shm::futex_wake_all(&g_seq);
}

void wait_prior_ops(int fd, const FdMeta& meta, uint64_t my_gen) {
  while (true) {
    uint32_t seq;
    bool has_prior = false;
    {
      shm::Hold h(g_lock);
      for (const auto& e : entries()) {
        if (!e.used || e.done || e.gen >= my_gen) continue;
        if (e.fd == fd || (meta.ino != 0 && e.ino == meta.ino && e.dev == meta.dev)) {
          has_prior = true;
          break;
        }
      }
      if (!has_prior) return;
      seq = g_seq.load(std::memory_order_acquire);
    }
    bool interrupted = false;
    shm::wait(&g_seq, seq, -1, &interrupted);
  }
}

int execute_validated(uint64_t uaiocbp, const DarwinAiocb& cb, Kind kind, const FdMeta& meta,
                      bool notify, const Ops& ops, int* io_err_out = nullptr) {
  uint64_t gen = 0;
  int slot = reserve_slot(uaiocbp, cb.fildes, meta, &gen);
  if (slot < 0) return d::EAGAIN_;

  ssize_t r = 0;
  int io_err = 0;
  const size_t nbytes = static_cast<size_t>(cb.nbytes);
  if ((kind == Kind::kRead || kind == Kind::kWrite) && nbytes > 0 &&
      !ops.range_in_guest(cb.buf, nbytes)) {
    r = -1;
    errno = EFAULT;
  } else if (kind == Kind::kRead) {
    const iovec iov{reinterpret_cast<void*>(cb.buf), nbytes};
    const off_t offset = static_cast<off_t>(cb.offset);
    ops.prepare_read(cb.fildes, &iov, 1, &offset);
    do {
      r = pread(cb.fildes, reinterpret_cast<void*>(cb.buf), nbytes, static_cast<off_t>(cb.offset));
      if (r < 0 && errno == EFAULT && ops.prepare_write && ops.prepare_write(cb.buf, nbytes)) {
        r = pread(cb.fildes, reinterpret_cast<void*>(cb.buf), nbytes, static_cast<off_t>(cb.offset));
      }
    } while (r < 0 && errno == EINTR);
  } else if (kind == Kind::kWrite) {
    const bool append = (meta.fl & O_APPEND) != 0;
    do {
      r = append ? write(cb.fildes, reinterpret_cast<const void*>(cb.buf), nbytes)
                 : pwrite(cb.fildes, reinterpret_cast<const void*>(cb.buf), nbytes,
                          static_cast<off_t>(cb.offset));
    } while (r < 0 && errno == EINTR);
  } else if (kind == Kind::kFsync) {
    wait_prior_ops(cb.fildes, meta, gen);
    do {
      r = fsync(cb.fildes);
    } while (r < 0 && errno == EINTR);
  } else {
    wait_prior_ops(cb.fildes, meta, gen);
    do {
      r = fdatasync(cb.fildes);
    } while (r < 0 && errno == EINTR);
  }

  if (r < 0) {
    io_err = d::err(errno);
    r = -1;
  }

  complete_slot(slot, gen, io_err, static_cast<int64_t>(r));
  if (io_err_out) *io_err_out = io_err;
  if (notify && cb.sigevent.notify == kSigevSignal && ops.deliver_signal) {
    ops.deliver_signal(cb.sigevent.signo);
  }
  return 0;
}

int submit_one(uint64_t uaiocbp, const DarwinAiocb& cb, Kind kind, bool notify, const Ops& ops,
               int* io_err_out = nullptr) {
  FdMeta meta{};
  if (int e = validate_request(cb, kind, ops, &meta)) return e;
  return execute_validated(uaiocbp, cb, kind, meta, notify, ops, io_err_out);
}

Sys do_aio_rw(uint64_t uaiocbp, Kind kind, const Ops& ops) {
  DarwinAiocb cb{};
  if (!uaiocbp || !ops.copy_in(&cb, uaiocbp, sizeof cb)) return Sys::fail(d::EFAULT_);
  int e = submit_one(uaiocbp, cb, kind, true, ops);
  return e ? Sys::fail(e) : Sys::ok(0);
}

Sys do_aio_fsync(int op, uint64_t uaiocbp, const Ops& ops) {
  Kind kind;
  if (op == kDarwinOSync || op == 0) {
    kind = Kind::kFsync;
  } else if (op == kDarwinODSync) {
    kind = Kind::kDsync;
  } else {
    return Sys::fail(d::EINVAL_);
  }
  DarwinAiocb cb{};
  if (!uaiocbp || !ops.copy_in(&cb, uaiocbp, sizeof cb)) return Sys::fail(d::EFAULT_);
  int e = submit_one(uaiocbp, cb, kind, true, ops);
  return e ? Sys::fail(e) : Sys::ok(0);
}

Sys do_aio_error(uint64_t uaiocbp) {
  if (!uaiocbp) return Sys::fail(d::EINVAL_);
  shm::Hold h(g_lock);
  for (const auto& e : entries()) {
    if (e.used && e.uaiocbp == uaiocbp) {
      return Sys::ok(static_cast<uint64_t>(e.done ? e.err : d::EINPROGRESS_));
    }
  }
  return Sys::fail(d::EINVAL_);
}

Sys do_aio_return(uint64_t uaiocbp) {
  if (!uaiocbp) return Sys::fail(d::EINVAL_);
  shm::Hold h(g_lock);
  for (auto& e : entries()) {
    if (e.used && e.uaiocbp == uaiocbp) {
      if (!e.done) return Sys::fail(d::EINPROGRESS_);
      int64_t ret = e.ret;
      e.used = false;
      while (g_entry_end && !g_entries[g_entry_end - 1].used) --g_entry_end;
      return Sys::ok(static_cast<uint64_t>(ret));
    }
  }
  return Sys::fail(d::EINVAL_);
}

Sys do_aio_cancel(int fd, uint64_t uaiocbp, const Ops& ops) {
  if (fd < 0 || fd == ops.log_fd || fcntl(fd, F_GETFL) < 0) return Sys::fail(d::EBADF_);
  if (uaiocbp) {
    DarwinAiocb cb{};
    if (!ops.copy_in(&cb, uaiocbp, sizeof cb)) return Sys::fail(d::EFAULT_);
    if (cb.fildes != fd) return Sys::fail(d::EBADF_);
  }
  shm::Hold h(g_lock);
  for (const auto& e : entries()) {
    if (!e.used || e.fd != fd) continue;
    if (uaiocbp && e.uaiocbp != uaiocbp) continue;
    if (!e.done) return Sys::ok(kAioNotCanceled);
  }
  return Sys::ok(kAioAllDone);
}

Sys do_aio_suspend(uint64_t list_addr, int nent, uint64_t timeout_addr, const Ops& ops,
                   ThreadHost* cancel_th) {
  if (nent < 1 || static_cast<size_t>(nent) > kMaxEntries) return Sys::fail(d::EINVAL_);
  bool has_timeout = timeout_addr != 0;
  int64_t deadline = 0;
  if (has_timeout) {
    d::timespec_ ts{};
    if (!ops.copy_in(&ts, timeout_addr, sizeof ts)) return Sys::fail(d::EFAULT_);
    if (ts.sec < 0 || ts.nsec < 0 || ts.nsec >= 1000000000ll) return Sys::fail(d::EINVAL_);
    int64_t t = now_ns();
    int64_t dur = ts.sec > (INT64_MAX - ts.nsec) / 1000000000ll
                      ? INT64_MAX
                      : ts.sec * 1000000000ll + ts.nsec;
    deadline = dur > INT64_MAX - t ? INT64_MAX : t + dur;
  }

  uint64_t ptrs[kMaxEntries];
  if (!list_addr || !ops.copy_in(ptrs, list_addr, static_cast<size_t>(nent) * sizeof(uint64_t))) {
    return Sys::fail(d::EFAULT_);
  }

  while (true) {
    uint32_t seq;
    bool any_pending = false;
    {
      shm::Hold h(g_lock);
      if (!g_entry_end) return Sys::fail(d::EINVAL_);
      for (int i = 0; i < nent; ++i) {
        uint64_t p = ptrs[i];
        if (!p) continue;
        for (const auto& e : entries()) {
          if (e.used && e.uaiocbp == p) {
            if (e.done) return Sys::ok(0);
            any_pending = true;
          }
        }
      }
      seq = g_seq.load(std::memory_order_acquire);
    }

    int64_t left = -1;
    if (has_timeout) {
      left = deadline - now_ns();
      if (left <= 0) return Sys::fail(d::EAGAIN_);
    } else if (!any_pending) {
      return Sys::fail(d::EINVAL_);
    }

    if (cancel_th) {
      __atomic_store_n(&cancel_th->location_wait, &g_seq, __ATOMIC_SEQ_CST);
      if (pthread_cancel::should_cancel_active(&cancel_th->cancel_flags)) {
        __atomic_store_n(&cancel_th->location_wait, nullptr, __ATOMIC_RELEASE);
        return Sys::fail(d::EINTR_);
      }
    }
    bool interrupted = false;
    bool woke = shm::wait(&g_seq, seq, left, &interrupted);
    if (cancel_th) __atomic_store_n(&cancel_th->location_wait, nullptr, __ATOMIC_RELEASE);
    if (interrupted || (cancel_th && pthread_cancel::should_cancel_active(&cancel_th->cancel_flags)))
      return Sys::fail(d::EINTR_);
    if (!woke && has_timeout) {
      shm::Hold h(g_lock);
      for (int i = 0; i < nent; ++i) {
        uint64_t p = ptrs[i];
        if (!p) continue;
        for (const auto& e : entries()) {
          if (e.used && e.uaiocbp == p && e.done) return Sys::ok(0);
        }
      }
      return Sys::fail(d::EAGAIN_);
    }
  }
}

Sys do_lio_listio(int mode, uint64_t list_addr, int nent, uint64_t sig_addr, const Ops& ops) {
  if (mode != kLioNoWait && mode != kLioWait) return Sys::fail(d::EINVAL_);
  if (nent < 1 || nent > kAioListioMax) return Sys::fail(d::EINVAL_);

  DarwinSigevent sig{};
  const bool has_sig = mode == kLioNoWait && sig_addr != 0;
  if (has_sig) {
    if (!ops.copy_in(&sig, sig_addr, sizeof sig)) return Sys::fail(d::EFAULT_);
    if (int e = validate_sigevent(sig)) return Sys::fail(e);
  }

  uint64_t ptrs[kAioListioMax];
  if (!list_addr || !ops.copy_in(ptrs, list_addr, static_cast<size_t>(nent) * sizeof(uint64_t))) {
    return Sys::fail(d::EFAULT_);
  }

  struct Prepared {
    uint64_t uaiocbp;
    DarwinAiocb cb;
    Kind kind;
    FdMeta meta;
  };
  Prepared items[kAioListioMax];
  int count = 0;
  for (int i = 0; i < nent; ++i) {
    uint64_t p = ptrs[i];
    if (!p) continue;
    DarwinAiocb cb{};
    if (!ops.copy_in(&cb, p, sizeof cb)) return Sys::fail(d::EFAULT_);
    Kind kind;
    if (cb.lio_opcode == kLioNop) {
      continue;
    } else if (cb.lio_opcode == kLioRead) {
      kind = Kind::kRead;
    } else if (cb.lio_opcode == kLioWrite) {
      kind = Kind::kWrite;
    } else {
      return Sys::fail(d::EINVAL_);
    }
    FdMeta meta{};
    if (int e = validate_request(cb, kind, ops, &meta)) return Sys::fail(e);
    items[count++] = {p, cb, kind, meta};
  }

  bool had_error = false;
  bool had_again = false;
  int submitted = 0;
  for (int i = 0; i < count; ++i) {
    int io_err = 0;
    int e = execute_validated(items[i].uaiocbp, items[i].cb, items[i].kind, items[i].meta,
                              false, ops, &io_err);
    if (e == d::EAGAIN_) {
      had_again = true;
    } else if (e != 0) {
      had_error = true;
    } else {
      ++submitted;
      if (mode == kLioWait && io_err != 0) had_error = true;
    }
  }

  if (mode == kLioNoWait && has_sig && sig.notify == kSigevSignal && submitted > 0 &&
      ops.deliver_signal) {
    ops.deliver_signal(sig.signo);
  }
  if (had_again) return Sys::fail(d::EAGAIN_);
  if (had_error) return Sys::fail(d::EIO_);
  return Sys::ok(0);
}

}

bool call(int num, const uint64_t* a, Sys* out, const Ops& ops, ThreadHost* th) {
  switch (num) {
    case B_aio_fsync:
      *out = do_aio_fsync(static_cast<int>(a[0]), a[1], ops);
      return true;
    case B_aio_return:
      *out = do_aio_return(a[0]);
      return true;
    case B_aio_suspend:
    case B_aio_suspend_nocancel:
      *out = do_aio_suspend(a[0], static_cast<int>(a[1]), a[2], ops,
                            num == B_aio_suspend ? th : nullptr);
      return true;
    case B_aio_cancel:
      *out = do_aio_cancel(static_cast<int>(a[0]), a[1], ops);
      return true;
    case B_aio_error:
      *out = do_aio_error(a[0]);
      return true;
    case B_aio_read:
      *out = do_aio_rw(a[0], Kind::kRead, ops);
      return true;
    case B_aio_write:
      *out = do_aio_rw(a[0], Kind::kWrite, ops);
      return true;
    case B_lio_listio:
      *out = do_lio_listio(static_cast<int>(a[0]), a[1], static_cast<int>(a[2]), a[3], ops);
      return true;
    default:
      return false;
  }
}

void reset() {
  g_lock.s_.store(0, std::memory_order_relaxed);
  memset(g_entries, 0, sizeof g_entries);
  g_entry_end = 0;
  g_next_gen = 1;
  g_seq.fetch_add(1, std::memory_order_relaxed);
}

}
