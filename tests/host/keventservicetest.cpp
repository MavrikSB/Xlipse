// SPDX-License-Identifier: GPL-3.0-or-later
#include <pthread.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>

#include <atomic>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "../../kernel/ipc.h"
#include "../../kernel/kevent.h"
#include "../../kernel/log.h"
#include "../../kernel/proc.h"
#include "../../kernel/shm.h"
#include "../../kernel/signals.h"
#include "../../kernel/threads.h"
#include "../../kernel/trap.h"

namespace {
using namespace idroid;
struct Event {
  uint64_t id;
  int16_t filter;
  uint16_t flags;
  int32_t qos;
  uint64_t udata;
  uint32_t fflags, xflags;
  int64_t data;
  uint64_t ext[4];
};
static_assert(sizeof(Event) == 72);
struct Batch {
  uint64_t id;
  Event events[16];
};
constexpr uint32_t kSelf = 0x103, kOther = 0x207;
constexpr int32_t kManager = 0x02000000;
unsigned requests[2], failures;
ipc::ReadyHook ready;
uint64_t token;
void (*on_peek)();
bool message;
uint32_t receive_msg_len;
bool receive_oversize;
uint64_t receiver_key = 1;
bool lose_receive_on_install;

void check(bool ok, const char* what) {
  if (!ok) {
    ++failures;
    fprintf(stderr, "FAIL: %s\n", what);
  }
}

int serve(uint64_t id, uint32_t thread, Event* changes, int count, Batch& batch, bool returning = false) {
  uint64_t left;
  return kevent::workloop_collect(id, reinterpret_cast<uint64_t>(changes), count,
      reinterpret_cast<uint64_t>(batch.events), 0, 0, &left, returning, thread);
}

void interleave() {
  Batch other{};
  Event trigger{99, -10, 0x11, 0x400, 0, 0x01000000, 0, 0, {}};
  check(serve(2, kOther, &trigger, 1, other) == 1 && other.events[0].id == 99, "other workloop");
}

void handoff() {
  Batch batch{};
  Event changes[] = {{69, -8, 1, 0x400, 0, 0, 0, 0, {}},
                     {71, -10, 0x11, 0x400, 0, 0x01000000, 0, 0, {}}};
  check(serve(3, kSelf, changes, 1, batch) == 0, "register empty port");
  changes[0].flags = 4;
  on_peek = [] {
    Batch other{};
    Event first{70, -10, 0x11, 0x400, 0, 0x01000000, 0, 0, {}};
    check(serve(3, kOther, &first, 1, other) == 1 && other.events[0].id == 70, "new servicer");
  };
  check(serve(3, kSelf, changes, 2, batch) == 0 && !on_peek, "respect servicer acquired during changes");
  constexpr uint32_t rebound = 0x30b;
  kevent::workloop_rebind_thread(3, kOther, rebound);
  check(serve(3, kOther, nullptr, 0, batch) == 0, "old port cannot drain after rebind");
  check(serve(3, rebound, nullptr, 0, batch, true) == 1 && batch.events[0].id == 71,
        "rebound servicer drains pending work");
  changes[0].flags = 2;
  check(serve(3, rebound, changes, 1, batch, true) == 0, "empty return releases service");
  check(serve(3, kSelf, changes + 1, 1, batch) == 1 && batch.events[0].id == 71,
        "another worker can take the idle queue");
  check(serve(3, kSelf, nullptr, 0, batch, true) == 0, "release final servicer");
}

void ownership(uint32_t owner, bool overlap, bool expected) {
  static uint64_t id = 10;
  ++id;
  uint64_t state = owner;
  Event changes[] = {
      {id + 100, -8, 1, 0x400, 0, 0, 0, 0, {}},
      {id, -17, 1, 0x400, 0, 1, 0, 0, {0, reinterpret_cast<uint64_t>(&state), 0, 0}}};
  Batch result{};
  on_peek = overlap ? interleave : nullptr;
  int n = serve(id, kSelf, changes, 2, result);
  check(!on_peek, "port scanned");
  check(expected ? n == 1 && result.events[0].id == id : n == 0,
        expected ? "deliver to serving owner" : "defer for foreign owner");
  for (auto& change : changes) change.flags = 2;
  check(serve(id, kSelf, changes, 2, result) == 0, "withdraw");
}

void busy() {
  unsigned before = requests[0];
  for (int i = 0; i < 64; ++i) ready(token);
  check(requests[0] == before, "no worker request for a busy port");
  check(!kevent::workq_pending(false), "no empty rescan for a busy port");
}

void busy_with_other_work() {
  busy();
  unsigned before = requests[0];
  Event other{52, -10, 0x11, 0x400, 0, 0x01000000, 0, 0, {}};
  kevent::workq_apply(reinterpret_cast<uint64_t>(&other), 1);
  check(requests[0] == before + 1 && kevent::workq_pending(false), "unrelated work still wakes");
  check(!kevent::workq_pending(true), "manager isolation");
}

void workq() {
  Event changes[] = {{51, -8, 1, 0x400, 0, 0, 0, 0, {}},
                     {53, -10, 0x11, kManager, 0, 0x01000000, 0, 0, {}}};
  kevent::workq_apply(reinterpret_cast<uint64_t>(changes), 2);
  Event events[16]{};
  uint64_t left;
  auto drain = [&](bool manager) {
    bool pending = false;
    int n = kevent::workq_collect(0, 0, reinterpret_cast<uint64_t>(events), 0, 0, &left, manager,
                                  manager ? nullptr : &pending);
    if (!manager) check(pending == kevent::workq_pending(false), "pending snapshot");
    return n;
  };
  check(requests[1] == 1 && drain(true) == 1 && events[0].id == 53, "manager delivery");
  on_peek = busy;
  check(drain(false) == 0 && !on_peek, "empty Mach lookup");
  check(kevent::workq_pending(false), "busy port rechecked after its producer finishes");
  on_peek = busy_with_other_work;
  check(drain(false) == 0 && !on_peek, "arrival while busy");
  check(kevent::workq_pending(false), "rescan after lookup");
  message = true;
  check(drain(false) == 2 && events[0].id == 51 && events[1].id == 52,
        "deliver pending port and unrelated work");
  message = false;
  check(drain(false) == 0, "clear level readiness");
  check(!kevent::workq_pending(false), "queue drained");

  Event burst[17]{};
  for (unsigned i = 0; i < 17; ++i) burst[i] = {100 + i, -10, 0x11, 0x400, 0, 0x01000000, 0, 0, {}};
  kevent::workq_apply(reinterpret_cast<uint64_t>(burst), 17);
  check(drain(false) == 16 && kevent::workq_pending(false), "full batch with work remaining");
  check(drain(false) == 1 && !kevent::workq_pending(false), "last worker drains remainder");
}
void batch() {
  Event ports[130]{};
  for (unsigned i = 0; i < 130; ++i) ports[i] = {300 + i, -8, 1, 0x400, 0, 0, 0, 0, {}};
  kevent::workq_apply(reinterpret_cast<uint64_t>(ports), 130);
  Event user{200, -10, 0x11, 0x400, 0, 0x01000000, 0, 0, {}};
  kevent::workq_apply(reinterpret_cast<uint64_t>(&user), 1);
  Event events[16]{};
  uint64_t left;
  int n = kevent::workq_collect(0, 0, reinterpret_cast<uint64_t>(events), 0, 0, &left, false, nullptr);
  check(n == 1 && events[0].id == 200, "event behind a batch of empty ports");
  for (auto& port : ports) port.flags = 2;
  kevent::workq_apply(reinterpret_cast<uint64_t>(ports), 130);
  check(!kevent::workq_pending(false), "batch drained");
}
void rejected_install() {
  Batch result{};
  Event watch{702, -8, 1, 0x400, 0, 0, 0, 0, {}};
  lose_receive_on_install = true;
  check(serve(702, kSelf, &watch, 1, result) == 1 && !lose_receive_on_install &&
            (result.events[0].flags & 0x4000) && result.events[0].data == 2,
        "lost receive right reports EV_ERROR and ENOENT");
  watch.flags = 4;
  check(serve(702, kSelf, &watch, 1, result, true) == 1 &&
            (result.events[0].flags & 0x4000) && result.events[0].data == 2,
        "failed add leaves no watch to enable");
  watch.flags = 1;
  message = true;
  check(serve(702, kSelf, &watch, 1, result, true) == 1 &&
            !(result.events[0].flags & 0x4000) && result.events[0].id == 702,
        "fresh add after receive right returns observes the queued message");
  watch.flags = 2;
  message = false;
  check(serve(702, kSelf, &watch, 1, result, true) == 0, "withdraw retried watch");
}

void reused_receiver(bool consume) {
  Batch result{};
  Event watch{700 + static_cast<uint64_t>(consume), -8, 1, 0x400, 0,
              consume ? static_cast<uint32_t>(0x2) : 0u, 0, 0, {}};
  check(serve(700 + consume, kSelf, &watch, 1, result) == 0, "register original receiver");
  const uint64_t original = receiver_key;
  ++receiver_key;
  message = true;
  ready(token);
  check(serve(700 + consume, kSelf, nullptr, 0, result, true) == 0,
        consume ? "old knote cannot receive from a replacement" : "old knote cannot peek at a replacement");
  check(message, "replacement's message stays queued");
  watch.flags = 4;
  check(serve(700 + consume, kSelf, &watch, 1, result, true) == 0,
        "re-enable cannot redirect a retained watch");
  const uint64_t stale = token;
  watch.flags = 5;
  watch.fflags = 0;
  watch.udata = 17;
  check(serve(700 + consume, kSelf, &watch, 1, result, true) == 1 &&
            result.events[0].udata == 17 && token != stale,
        "explicit re-add binds the queued replacement with a new cookie");
  const uint64_t fresh = token;
  message = false;
  check(serve(700 + consume, kSelf, nullptr, 0, result, true) == 0, "drain replacement readiness");
  message = true;
  ready(stale);
  check(serve(700 + consume, kSelf, nullptr, 0, result, true) == 0, "delayed old hook stays retired");
  ready(fresh);
  check(serve(700 + consume, kSelf, nullptr, 0, result, true) == 1, "new hook reports later arrival");
  message = false;
  check(serve(700 + consume, kSelf, &watch, 1, result, true) == 0 && token == fresh,
        "same-receiver re-add keeps its cookie");
  watch.flags = 2;
  check(serve(700 + consume, kSelf, &watch, 1, result, true) == 0, "withdraw replacement watch");
  receiver_key = original;
  message = false;
}

struct Event64 {
  uint64_t id;
  int16_t filter;
  uint16_t flags;
  uint32_t fflags;
  int64_t data;
  uint64_t udata;
  uint64_t ext[2];
};
static_assert(sizeof(Event64) == 48);

int kevent64(uint64_t kq, Event64* change, Event64* out, int64_t seconds) {
  int64_t timeout[2] = {seconds, 0};
  uint64_t args[8] = {kq, reinterpret_cast<uint64_t>(change), change ? 1u : 0u,
                      reinterpret_cast<uint64_t>(out), out ? 1u : 0u, 0,
                      reinterpret_cast<uint64_t>(timeout), 0};
  trap::Ctx ctx{};
  auto r = kevent::kevent(ctx, 369, args);
  return r.err ? -1 : static_cast<int>(r.v0);
}

int g_sv[2];
uint64_t g_observer;

void rearmed() {
  auto q = kevent::kqueue_create(), observer = kevent::kqueue_create();
  check(!q.err && !observer.err && !socketpair(AF_UNIX, SOCK_STREAM, 0, g_sv), "rearmed setup");
  g_observer = observer.v0;
  Event64 level{static_cast<uint64_t>(g_sv[0]), -1, 1, 0, 0, 0, {}};
  Event64 port{400, -8, 1, 0, 0, 0, {}};
  Event64 once{static_cast<uint64_t>(g_sv[0]), -1, 0x11, 0, 0, 0, {}};
  Event64 out{};
  kevent64(q.v0, &level, nullptr, 0);
  kevent64(g_observer, &once, nullptr, 0);
  check(write(g_sv[1], "x", 1) == 1 && kevent64(g_observer, nullptr, &out, 5) == 1, "read watch active");
  char buf[8];
  check(read(g_sv[0], buf, sizeof buf) == 1, "drained");
  kevent64(q.v0, &port, nullptr, 0);
  on_peek = [] {
    Event64 again{static_cast<uint64_t>(g_sv[0]), -1, 0x11, 0, 0, 0, {}}, seen{};
    kevent64(g_observer, &again, nullptr, 0);
    check(write(g_sv[1], "y", 1) == 1 && kevent64(g_observer, nullptr, &seen, 5) == 1, "ready again during lookup");
  };
  timespec start, end;
  clock_gettime(CLOCK_MONOTONIC, &start);
  int n = kevent64(q.v0, nullptr, &out, 3);
  clock_gettime(CLOCK_MONOTONIC, &end);
  check(!on_peek, "port looked up");
  check(n == 1 && out.id == static_cast<uint64_t>(g_sv[0]) && out.filter == -1 && end.tv_sec - start.tv_sec < 2,
        "rearmed descriptor delivered without waiting");
  kevent::fd_closed(static_cast<int>(q.v0));
  kevent::fd_closed(static_cast<int>(g_observer));
  close(static_cast<int>(q.v0));
  close(static_cast<int>(g_observer));
  close(g_sv[0]);
  close(g_sv[1]);
}

void stack_data_bounds() {
  auto q = kevent::kqueue_create();
  check(!q.err, "stack_data kq");
  trap::Ctx ctx{};
  Event add{750, -8, 1 , 0, 0, 2 , 0, 0, {}};
  uint64_t add_args[8] = {q.v0, reinterpret_cast<uint64_t>(&add), 1, 0, 0, 0, 0, 0x1 };
  auto ra = kevent::kevent(ctx, 374, add_args);
  check(!ra.err && ra.v0 == 0, "stack_data add machport");

  alignas(8) uint8_t arena[192];
  auto reset_arena = [&] { memset(arena, 0xA5, sizeof arena); };
  auto guards_ok = [&](size_t off, size_t len) {
    for (size_t i = 0; i < off; ++i)
      if (arena[i] != 0xA5) return false;
    for (size_t i = off + len; i < sizeof arena; ++i)
      if (arena[i] != 0xA5) return false;
    return true;
  };

  reset_arena();
  message = true;
  receive_msg_len = 32;
  receive_oversize = false;
  ready(token);
  Event out{};
  uint64_t avail = 64;
  uint64_t base = reinterpret_cast<uint64_t>(arena + 64);
  uint64_t qos_args[8] = {q.v0, 0, 0, reinterpret_cast<uint64_t>(&out), 1, base,
                          reinterpret_cast<uint64_t>(&avail), 0x9 };
  auto r = kevent::kevent(ctx, 374, qos_args);
  check(!r.err && r.v0 == 1 && out.fflags == 0, "stack_data minimal trailer succeeds");
  check(out.ext[0] == base + 24 && out.ext[1] == 32 && avail == 24, "stack_data exact top and left");
  bool payload_ok = true;
  for (size_t i = 0; i < 40; ++i)
    if (arena[64 + 24 + i] != static_cast<uint8_t>(0x30 + i)) payload_ok = false;
  check(payload_ok, "stack_data moved message + trailer intact");
  check(guards_ok(64, 64), "stack_data sentinels untouched");

  reset_arena();
  message = true;
  receive_msg_len = 32;
  ready(token);
  out = {};
  avail = 40;
  base = reinterpret_cast<uint64_t>(arena + 68);
  qos_args[5] = base;
  r = kevent::kevent(ctx, 374, qos_args);
  check(!r.err && r.v0 == 1 && out.fflags == 0, "stack_data unaligned exact fit succeeds");
  check(out.ext[0] == base && out.ext[1] == 32 && avail == 0, "stack_data clamps dst to data_bottom");
  check(guards_ok(68, 40), "stack_data unaligned sentinels untouched");

  reset_arena();
  message = true;
  receive_msg_len = 60;
  receive_oversize = true;
  ready(token);
  out = {};
  avail = 64;
  base = reinterpret_cast<uint64_t>(arena + 64);
  qos_args[5] = base;
  r = kevent::kevent(ctx, 374, qos_args);
  check(!r.err && r.v0 == 1 && out.fflags == 0x10004008u && avail == 64,
        "stack_data rejects full > room without underflow");
  check(guards_ok(64, 64), "stack_data oversize sentinels untouched");

  message = false;
  receive_msg_len = 0;
  receive_oversize = false;
  add.flags = 2 ;
  kevent::kevent(ctx, 374, add_args);
  kevent::fd_closed(static_cast<int>(q.v0));
  close(static_cast<int>(q.v0));
}

void qos_data_wrap() {
  auto q = kevent::kqueue_create();
  check(!q.err, "qos_data_wrap kq");
  trap::Ctx ctx{};
  Event out{};
  uint8_t buf[16]{};
  uint64_t avail = UINT64_MAX;
  uint64_t args[8] = {q.v0, 0, 0, reinterpret_cast<uint64_t>(&out), 1,
                      reinterpret_cast<uint64_t>(buf), reinterpret_cast<uint64_t>(&avail),
                      0x1 };
  auto r = kevent::kevent(ctx, 374, args);
  check(r.err == 14 , "kevent_qos rejects wrapping data_out + avail");
  avail = sizeof buf;
  r = kevent::kevent(ctx, 374, args);
  check(!r.err && r.v0 == 0, "kevent_qos kq usable after wrap error");
  kevent::fd_closed(static_cast<int>(q.v0));
  close(static_cast<int>(q.v0));
}

void timeout_validation() {
  auto q = kevent::kqueue_create();
  check(!q.err, "timeout_validation kq");
  if (q.err) return;
  alarm(15);
  trap::Ctx ctx{};
  Event64 out{};
  auto call_ts = [&](int64_t sec, int64_t nsec, uint32_t flags = 0) {
    int64_t ts[2] = {sec, nsec};
    uint64_t args[8] = {q.v0, 0, 0, reinterpret_cast<uint64_t>(&out), 1, flags,
                        reinterpret_cast<uint64_t>(ts), 0};
    return kevent::kevent(ctx, 369, args);
  };
  check(call_ts(-1, 0).err == 22 , "negative tv_sec rejected");
  check(call_ts(0, -1).err == 22 , "negative tv_nsec rejected");
  check(call_ts(0, 1000000000ll).err == 22 , "tv_nsec >= 1e9 rejected");
  auto imm = call_ts(60, 0, 0x1 );
  check(!imm.err && imm.v0 == 0, "KEVENT_FLAG_IMMEDIATE ignores supplied timeout");

  Event64 reg{888, -10 , 1 , 0, 0, 0, {}};
  bool registered = kevent64(q.v0, &reg, nullptr, 0) == 0;
  check(registered, "register user event for huge timeout");
  if (registered) {
    struct WakeArg { uint64_t kq; };
    WakeArg warg{q.v0};
    pthread_t th{};
    bool spawned = pthread_create(&th, nullptr, [](void* p) -> void* {
            usleep(20000);
            Event64 trig{888, -10, 0, 0x01000000 , 0, 0, {}};
            kevent64(static_cast<WakeArg*>(p)->kq, &trig, nullptr, 0);
            return nullptr;
          }, &warg) == 0;
    check(spawned, "spawn waker thread");
    if (spawned) {
      auto r = call_ts(INT64_MAX / 2, 0);
      pthread_join(th, nullptr);
      check(!r.err && r.v0 == 1 && out.id == 888, "huge valid timeout waits cleanly without overflow");
    }
  }
  alarm(0);
  kevent::fd_closed(static_cast<int>(q.v0));
  close(static_cast<int>(q.v0));
}
}

namespace idroid {
bool thread_ending() { return false; }
bool guest_signal_has_pending(ThreadHost*) { return false; }
int create_host_thread(pthread_t* t, const pthread_attr_t* attr, void* (*main)(void*), void* arg) {
  return pthread_create(t, attr, main, arg);
}
namespace shm {
bool wait(std::atomic<uint32_t>*, uint32_t, int64_t, bool*) { return false; }
}
uint32_t g_log_mask;
void logf(const char*, ...) {}
ThreadHost* current_thread() { return nullptr; }
namespace commpage { uint64_t absolute_time() { return 0; } }
namespace darwin { int err(int e) { return e; } }
namespace proc {
std::atomic<uint32_t>* events_word() { return nullptr; }
bool poll_children() { return false; }
int32_t self_pid() { return 1; }
void unwatch_exit(ExitWatch*) {}
bool event_state(int32_t, uint32_t*, uint32_t*, bool*, int32_t*, ExitWatch**) { return false; }
void post_signal(int32_t, int) {}
uint32_t signal_posts(int32_t, int) { return 0; }
void set_signal_watched(bool) {}
uint32_t watch_signal(int32_t) { return 0; }
bool watch_proc(int32_t, uint32_t*, uint32_t*, bool*, int32_t*, ExitWatch**) { return false; }
void unwatch_proc(int32_t) {}
void event_states(EventState*, int) {}
void signal_posts_all(int32_t, uint32_t (&out)[32]) {
  for (auto& n : out) n = 0;
}
}
namespace threads {
void workloop_request(uint64_t, int32_t) {}
void kevent_request(bool manager) { ++requests[manager]; }
}
namespace trap {
bool icmp_poll_err_is_readable(int) { return false; }
bool necp_has_route_watch() { return false; }
void necp_route_event() {}
void necp_route_tick() {}
bool copy_in(void* dst, uint64_t src, size_t n) {
  if (!n) return true;
  if (!src) return false;
  iovec local{dst, n}, remote{reinterpret_cast<void*>(src), n};
  return process_vm_readv(getpid(), &local, 1, &remote, 1, 0) == static_cast<ssize_t>(n);
}
bool copy_out(uint64_t dst, const void* src, size_t n) {
  if (!n) return true;
  if (!dst) return false;
  iovec local{const_cast<void*>(src), n}, remote{reinterpret_cast<void*>(dst), n};
  return process_vm_writev(getpid(), &local, 1, &remote, 1, 0) == static_cast<ssize_t>(n);
}
}
namespace ipc {
void set_ready_batch_hook(ReadyBatchHook) {}
static void post(ReadyHook hook, uint64_t cookie) {
  ready = hook;
  token = cookie;
  ready(token);
}
uint64_t ready_hook_key(uint32_t) { return receiver_key; }
uint64_t set_ready_hook(uint32_t, ReadyHook hook, uint64_t cookie) {
  if (lose_receive_on_install) {
    lose_receive_on_install = false;
    return 0;
  }
  post(hook, cookie);
  return receiver_key;
}
void clear_ready_hook(uint32_t) {}
void set_ready_hook(uint32_t, ReadyHook hook, uint64_t cookie, const std::atomic<uint64_t>*) {
  post(hook, cookie);
}
void clear_ready_hook(uint32_t, uint64_t) {}
bool peek(uint32_t, uint32_t*, uint32_t*, uint64_t key) {
  if (auto run = on_peek) {
    on_peek = nullptr;
    run();
  }
  return message && (!key || key == receiver_key);
}
uint64_t receive_into(uint32_t, uint64_t options, uint64_t buf, uint32_t cap, uint32_t* out_size,
                      uint32_t*, bool* more, uint64_t key) {
  if (more) *more = false;
  if (key && key != receiver_key) return MACH_RCV_INVALID_NAME;
  if (!message) return MACH_RCV_TIMED_OUT;
  if (receive_msg_len) {
    const uint32_t tsize = ipc::trailer_size(options);
    const uint32_t total = receive_msg_len + tsize;
    if (!receive_oversize && total > cap) return 0x10004004u;
    const uint32_t nwrite = total < cap ? total : cap;
    uint8_t* p = reinterpret_cast<uint8_t*>(buf);
    for (uint32_t i = 0; i < nwrite; ++i) p[i] = static_cast<uint8_t>(0x30 + i);
    if (out_size) *out_size = receive_msg_len;
    message = false;
    return 0;
  }
  std::abort();
}
}
}

int main() {
  ownership(kSelf, false, true);
  ownership(kSelf, true, true);
  ownership(kOther, true, false);
  ownership(0, true, true);
  handoff();
  workq();
  batch();
  rearmed();
  rejected_install();
  reused_receiver(false);
  reused_receiver(true);
  stack_data_bounds();
  qos_data_wrap();
  timeout_validation();
  if (failures) return 1;
  puts("kevent: workloop ownership, workqueue rescan, batches and rearmed descriptors passed");
}
