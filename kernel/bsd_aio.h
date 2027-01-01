// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstddef>
#include <cstdint>
#include <sys/types.h>
#include <sys/uio.h>

#include "trap.h"

namespace idroid::bsd_aio {

inline constexpr int kAioAllDone = 0x1;
inline constexpr int kAioCanceled = 0x2;
inline constexpr int kAioNotCanceled = 0x4;

inline constexpr int kLioNop = 0x0;
inline constexpr int kLioRead = 0x1;
inline constexpr int kLioWrite = 0x2;
inline constexpr int kLioNoWait = 0x1;
inline constexpr int kLioWait = 0x2;
inline constexpr int kAioListioMax = 16;

inline constexpr int kSigevNone = 0;
inline constexpr int kSigevSignal = 1;
inline constexpr int kSigevThread = 3;

inline constexpr int kDarwinOSync = 0x0080;
inline constexpr int kDarwinODSync = 0x400000;

struct DarwinSigevent {
  int32_t notify;
  int32_t signo;
  uint64_t value;
  uint64_t notify_function;
  uint64_t notify_attributes;
};
static_assert(sizeof(DarwinSigevent) == 32);

struct DarwinAiocb {
  int32_t fildes;
  int32_t pad0;
  int64_t offset;
  uint64_t buf;
  uint64_t nbytes;
  int32_t reqprio;
  int32_t pad1;
  DarwinSigevent sigevent;
  int32_t lio_opcode;
  int32_t pad2;
};
static_assert(sizeof(DarwinAiocb) == 80);
static_assert(__builtin_offsetof(DarwinAiocb, offset) == 8);
static_assert(__builtin_offsetof(DarwinAiocb, buf) == 16);
static_assert(__builtin_offsetof(DarwinAiocb, nbytes) == 24);
static_assert(__builtin_offsetof(DarwinAiocb, reqprio) == 32);
static_assert(__builtin_offsetof(DarwinAiocb, sigevent) == 40);
static_assert(__builtin_offsetof(DarwinAiocb, lio_opcode) == 72);

struct Ops {
  bool (*copy_in)(void* dst, uint64_t src, size_t n);
  bool (*range_in_guest)(uint64_t addr, size_t n);
  bool (*prepare_write)(uint64_t addr, size_t n);
  void (*prepare_read)(int fd, const iovec* iov, int count, const off_t* offset);
  void (*deliver_signal)(int darwin_sig);
  int log_fd = 1000;
};

bool call(int num, const uint64_t* a, trap::Sys* out, const Ops& ops,
          idroid::ThreadHost* th = nullptr);

void reset();

}
