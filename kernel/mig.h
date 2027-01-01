// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstdint>
#include <vector>

#include "method_reply.h"
#include "trap.h"

namespace idroid::mig {

enum class Kobj : uint8_t { kNone, kTask, kHost, kHostPriv, kThread, kClock, kSemaphore, kIoMain, kMemEntry, kIoObject, kIoIterator, kIoConnect, kFileport, kIoSurface, kVoucher, kWorkInterval, kIoInterest, kEventlink, kTaskIdentityToken, kAuditSession, kTaskInfo, kProcessorSet, kTaskName, kKcdata, kCount };
inline constexpr int kKobjCount = static_cast<int>(Kobj::kCount);

Kobj kobject(uint32_t name);

struct Request {
  uint32_t bits, size, remote, local, voucher, id;
  const uint8_t* body;
  uint64_t kobj_data = 0;
  int32_t kobj_pid = -1;
  const uint8_t* data = nullptr;
  uint32_t data_size = 0;
  uint32_t nports = 0;
  uint32_t ports[8] = {};
  uint8_t port_disps[8] = {};
};

bool parse(Request& rq);

struct ReplySpec {
  int32_t ret = 0;
  std::vector<uint32_t> ports;
  uint32_t port_disposition = 17;
  uint64_t reply_notifier = 0;
  const void* ool = nullptr;
  uint32_t ool_len = 0;
  bool has_ool = false;
  std::vector<uint8_t> payload;
  MethodReply method;
  void method_output(const void* bytes, uint32_t len, const uint64_t* scalars, uint32_t count, uint64_t written) {
    if (ports.empty() && !has_ool && payload.empty() && method.write(bytes, len, scalars, count, written)) return;
    payload.reserve(16 + ((size_t{len} + 3) & ~size_t{3}) + 8ull * count);
    inband(bytes, len);
    u32(count);
    if (count) append(scalars, 8ull * count);
    u64(written);
  }
  void u32(uint32_t v) { append(&v, 4); }
  void u64(uint64_t v) { append(&v, 8); }
  void append(const void* p, size_t n) {
    if (!n) return;
    auto* b = static_cast<const uint8_t*>(p);
    payload.insert(payload.end(), b, b + n);
  }
  void pad() { while (payload.size() & 3) payload.push_back(0); }
  void cstr(const char* s, size_t n) { u32(0); u32(static_cast<uint32_t>(n)); append(s, n); pad(); }
  void inband(const void* p, uint32_t n) { u32(n); append(p, n); pad(); }
};

uint64_t serve(trap::Ctx& c, Kobj kind, const Request& rq, uint8_t* out, uint32_t cap,
               uint32_t* out_size, uint64_t* reply_notifier);

uint64_t task_limit_bytes();
uint64_t self_limit_bytes_remaining();

void before_fork();
void after_fork(bool child);

}
