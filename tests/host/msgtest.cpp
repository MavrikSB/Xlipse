// SPDX-License-Identifier: GPL-3.0-or-later

#include <pthread.h>
#include <unistd.h>

#include <atomic>
#include <csignal>
#include <sched.h>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "../../kernel/commpage.h"
#include "../../kernel/ipc.h"
#include "../../kernel/memobj.h"
#include "../../kernel/mig.h"
#include "../../kernel/proc.h"
#include "../../kernel/shm.h"
#include "../../kernel/signals.h"
#include "../../kernel/vm.h"

namespace idroid {
char g_exe_path[1024] = "/data/local/tmp/idroid/msgtest";
uint32_t g_log_mask = 0;
void logf(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc(10, stderr);
}
[[noreturn]] void fatal(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc(10, stderr);
  abort();
}

int create_host_thread(pthread_t* t, const pthread_attr_t* attr, void* (*fn)(void*), void* arg) {
  return pthread_create(t, attr, fn, arg);
}
static std::atomic<uint64_t> g_test_abs_time{0};
namespace commpage {
uint64_t absolute_time() { return g_test_abs_time.load(std::memory_order_acquire); }
}
namespace memobj {
void note_region(uint64_t, uint64_t) {}
}
namespace vm {
int map_anon(uint64_t* addr, uint64_t size, uint64_t, uint32_t, int) {
  void* p = calloc(1, size ? size : 1);
  if (!p) return 12;
  *addr = reinterpret_cast<uint64_t>(p);
  return 0;
}
int deallocate(uint64_t addr, uint64_t size) {
  (void)size;
  free(reinterpret_cast<void*>(addr));
  return 0;
}
}
namespace proc {
Cred g_cred{};
Cred& cred() { return g_cred; }
int32_t asid() { return 100000; }
}
namespace trap {
int32_t audit_auid_of(int32_t) { return -1; }
}
namespace gpu {
void event_port_gone(uint64_t) {}
}
namespace memobj {
void port_gone(uint64_t) {}
void task_gone(int) {}
}
namespace fileport {
void collect() {}
void port_gone(uint64_t) {}
}
namespace iosurface {
void port_gone(uint32_t) {}
}
namespace mig {
bool parse(Request&) { return false; }
uint64_t serve(trap::Ctx&, Kobj, const Request&, uint8_t*, uint32_t, uint32_t* out_size,
               uint64_t* reply_notifier) {
  *out_size = 0;
  *reply_notifier = 0;
  return 0;
}
}
}

using namespace idroid;

static int failures;

static void check(bool ok, const char* what) {
  if (!ok) {
    fprintf(stderr, "FAIL %s\n", what);
    ++failures;
  } else {
    printf("ok %s\n", what);
  }
}

struct Received {
  uint32_t size, copy, type, deallocate;
  uint64_t address;
};

static Received roundtrip(uint32_t port, uint32_t copy, uint32_t payload_size) {
  static uint8_t payload[256];
  for (uint32_t i = 0; i < payload_size; ++i) payload[i] = static_cast<uint8_t>(i * 7 + 1);

  uint8_t msg[24 + 4 + 16 + 8] = {};
  uint32_t bits = 0x80000000u | 20;
  uint32_t size = sizeof msg, remote = port, local = 0, id = 0x4242, ndesc = 1;
  uint64_t address = reinterpret_cast<uint64_t>(payload);
  memcpy(msg, &bits, 4);
  memcpy(msg + 4, &size, 4);
  memcpy(msg + 8, &remote, 4);
  memcpy(msg + 12, &local, 4);
  memcpy(msg + 20, &id, 4);
  memcpy(msg + 24, &ndesc, 4);
  memcpy(msg + 28, &address, 8);
  msg[28 + 8] = 0;
  msg[28 + 9] = static_cast<uint8_t>(copy);
  msg[28 + 11] = 1;
  memcpy(msg + 28 + 12, &payload_size, 4);

  trap::Ctx ctx{};
  ipc::MsgArgs a{};
  a.options = 1;
  a.bits = bits;
  a.send_size = size;
  a.remote = port;
  a.id = id;
  a.buf = reinterpret_cast<uint64_t>(msg);
  uint64_t r = ipc::mach_msg(ctx, a);
  check(r == ipc::MACH_MSG_SUCCESS, "send");

  uint8_t rcv[512 + 68] = {};
  ipc::MsgArgs b{};
  b.options = 2;
  b.buf = reinterpret_cast<uint64_t>(rcv);
  b.rcv_size = sizeof rcv;
  b.rcv_name = port;
  r = ipc::mach_msg(ctx, b);
  check(r == ipc::MACH_MSG_SUCCESS, "receive");

  Received got{};
  uint32_t rbits, rsize, rndesc;
  memcpy(&rbits, rcv, 4);
  memcpy(&rsize, rcv + 4, 4);
  memcpy(&rndesc, rcv + 24, 4);
  check((rbits & 0x80000000u) != 0, "received complex");
  check(rsize == size, "received size");
  check(rndesc == 1, "received descriptor count");
  memcpy(&got.address, rcv + 28, 8);
  got.deallocate = rcv[28 + 8];
  got.copy = rcv[28 + 9];
  got.type = rcv[28 + 11];
  memcpy(&got.size, rcv + 28 + 12, 4);
  check(got.type == 1 && got.copy == copy && got.size == payload_size, "received descriptor");
  if (got.address) {
    check(memcmp(reinterpret_cast<void*>(got.address), payload, payload_size) == 0, "received memory");
    vm::deallocate(got.address, got.size);
  }
  uint32_t trailer_size;
  memcpy(&trailer_size, rcv + rsize + 4, 4);
  check(trailer_size == 8, "received trailer");
  return got;
}

struct SemWaits {
  uint32_t sem;
  std::atomic<int> success, terminated, other;
};

static void* sem_waiter(void* arg) {
  SemWaits& w = *static_cast<SemWaits*>(arg);
  uint64_t r = ipc::semaphore_wait(w.sem, 3000000000ll);
  (r == 0 ? w.success : r == 37 ? w.terminated : w.other)++;
  return nullptr;
}

static bool sem_round(int n, void (*then)(uint32_t sem), int success, int terminated) {
  SemWaits w{ipc::semaphore_create(0), {0}, {0}, {0}};
  pthread_t t[4];
  for (int i = 0; i < n; ++i)
    if (pthread_create(&t[i], nullptr, sem_waiter, &w) != 0) fatal("msgtest: no thread");
  while (ipc::semaphore_waiters(w.sem) < n) usleep(50);
  then(w.sem);
  for (int i = 0; i < n; ++i) pthread_join(t[i], nullptr);
  return w.success == success && w.terminated == terminated && w.other == 0;
}

static void check_sem_rounds(int n, void (*then)(uint32_t sem), int success, int terminated, const char* what) {
  int bad = 0;
  for (int i = 0; i < 100; ++i) bad += !sem_round(n, then, success, terminated);
  if (bad) fprintf(stderr, "%d of 100 rounds differ: ", bad);
  check(bad == 0, what);
}

int main() {
  shm::init();
  ipc::init(static_cast<int32_t>(getpid()));
  uint32_t port = ipc::port_allocate(1);

  Received virt = roundtrip(port, 1, 64);
  check(virt.deallocate == 1, "virtual copy: receiver deallocates");

  Received phys = roundtrip(port, 0, 64);
  check(phys.deallocate == 0, "physical copy: receiver keeps it");

  {
    uint32_t a = ipc::io_object_port(7), b = ipc::io_object_port(7), c = ipc::io_object_port(8);
    uint64_t node = 0;
    check(a && a == b, "registry entry looked up again: the same name");
    check(c && c != a, "another entry: another name");
    check(ipc::kobject_of(b, &node) == mig::Kobj::kIoObject && node == 7, "the name is the entry's");
    ipc::port_deallocate(a);
    check(ipc::kobject_of(a, &node) == mig::Kobj::kIoObject, "released once, a reference is left");
    ipc::port_deallocate(a);
    check(ipc::kobject_of(a, nullptr) == mig::Kobj::kNone, "released twice, the name is gone");
    uint32_t d = ipc::io_object_port(7);
    check(d && ipc::kobject_of(d, &node) == mig::Kobj::kIoObject && node == 7, "looked up after that: a port again");
    bool same = true;
    for (int i = 0; i < 100000; ++i) same &= ipc::io_object_port(7) == d;
    check(same, "100000 lookups without a release: still the one name");
  }
  
  {
    uint32_t a = ipc::io_object_port(40000), b = ipc::io_object_port(40000);
    uint64_t node = 0;
    check(a && a == b, "a registry entry past 8192: one name too");
    check(ipc::kobject_of(b, &node) == mig::Kobj::kIoObject && node == 40000, "and it is the entry");
    ipc::port_deallocate(a);
    ipc::port_deallocate(b);
  }

  int first = ipc::task_create_for_spawn(101, ipc::current_task());
  check(first >= 0, "allocate first task");
  if (first >= 0) {
    ipc::task_destroy(first, 101);
    int next = ipc::task_create_for_spawn(102, ipc::current_task());
    check(next == first, "reuse task slot");
    ipc::task_destroy(first, 101);
    check(ipc::pid_of_task(next) == 102 && ipc::task_port_name(next, 102) != 0,
          "late cleanup preserves the new task and its port");
    if (next >= 0) ipc::task_destroy(next, 102);
    check(ipc::pid_of_task(next) == -1, "current owner can retire task");
  }

  {
    
    
    uint32_t sem = ipc::semaphore_create(0);
    ipc::kobject_destroy(sem);
    check(ipc::kobject_of(sem) == mig::Kobj::kSemaphore, "a semaphore outlives kobject_destroy");
    check(ipc::semaphore_signal(sem, false) == 0, "the semaphore still signals");
    check(ipc::semaphore_wait(sem, 0) == 0, "and its count is still there to take");
    check(ipc::semaphore_destroy(sem) == 0, "its owner can still destroy it");
    uint32_t thread = ipc::kobject_port(mig::Kobj::kThread, 0);
    ipc::kobject_destroy(thread);
    check(ipc::kobject_of(thread) == mig::Kobj::kNone, "a thread's port dies with it");
  }

  
  
  {
    uint32_t tsz = 0, inuse_before = 0, inuse_after = 0;
    check(ipc::port_space_basic_info(ipc::current_task(), tsz, inuse_before),
          "port_space_basic_info baseline");
    for (mig::Kobj kind : {mig::Kobj::kWorkInterval, mig::Kobj::kAuditSession}) {
      uint32_t name = ipc::kobject_port(kind, 123);
      uint64_t data = 0;
      check(name != 0 && ipc::kobject_of(name, &data) == kind && data == 123,
            "handle kobject created with expected kind and data");
      check(ipc::port_deallocate(name) == 0, "handle kobject first deallocate succeeds");
      check(ipc::kobject_of(name) == mig::Kobj::kNone, "handle kobject invalid after deallocate");
      check(ipc::port_deallocate(name) != 0, "handle kobject name removed from namespace");
      check(ipc::port_space_basic_info(ipc::current_task(), tsz, inuse_after) &&
                inuse_after == inuse_before,
            "handle kobject deallocate restores namespace inuse");

      name = ipc::kobject_port(kind, 456);
      check(name != 0 && ipc::port_mod_refs(name, 0 , +1) == 0,
            "handle kobject retain send right");
      check(ipc::port_deallocate(name) == 0 && ipc::kobject_of(name, &data) == kind && data == 456,
            "handle kobject survives while extra send uref remains");
      check(ipc::port_mod_refs(name, 0 , -1) == 0 &&
                ipc::kobject_of(name) == mig::Kobj::kNone,
            "handle kobject released when last send uref drops");
      check(ipc::port_space_basic_info(ipc::current_task(), tsz, inuse_after) &&
                inuse_after == inuse_before,
            "handle kobject mod_refs(-1) restores namespace inuse");

      
      bool churn_ok = true;
      for (int i = 0; i < 66000; ++i) {
        uint32_t p = ipc::kobject_port(kind, static_cast<uint64_t>(i));
        if (!p || ipc::port_deallocate(p) != 0) {
          churn_ok = false;
          break;
        }
      }
      check(churn_ok, "66000 independent alloc+dealloc cycles without exhausting ports");
      check(ipc::port_space_basic_info(ipc::current_task(), tsz, inuse_after) &&
                inuse_after == inuse_before,
            "independent churn leaves zero leaked namespace entries");
    }

    
    const int orig = ipc::current_task();
    bool teardown_ok = true;
    int32_t cpid = 201;
    for (mig::Kobj kind : {mig::Kobj::kWorkInterval, mig::Kobj::kAuditSession}) {
      int ct = ipc::task_create_for_spawn(cpid, orig);
      if (ct < 0) {
        teardown_ok = false;
        break;
      }
      ipc::become_task(ct);
      for (int i = 0; i < 35000; ++i) {
        if (!ipc::kobject_port(kind, static_cast<uint64_t>(i))) {
          teardown_ok = false;
          break;
        }
      }
      ipc::become_task(orig);
      ipc::task_destroy(ct, cpid);
      if (ipc::pid_of_task(ct) != -1) teardown_ok = false;
      ++cpid;
    }
    check(teardown_ok, "task_destroy reclaims 70000 unreleased kWorkInterval/kAuditSession ports");
    check(ipc::port_space_basic_info(ipc::current_task(), tsz, inuse_after) &&
              inuse_after == inuse_before,
          "teardown leaves caller namespace intact");
  }

  
  
  check_sem_rounds(1, [](uint32_t sem) { ipc::semaphore_signal(sem, false); ipc::semaphore_destroy(sem); }, 1, 0,
                   "semaphore signaled, then destroyed: the waiter succeeds");
  check_sem_rounds(3, [](uint32_t sem) { ipc::semaphore_signal(sem, true); ipc::semaphore_destroy(sem); }, 3, 0,
                   "semaphore signaled for all, then destroyed: every waiter succeeds");
  check_sem_rounds(2, [](uint32_t sem) { ipc::semaphore_signal(sem, false); ipc::semaphore_destroy(sem); }, 1, 1,
                   "semaphore signaled once, then destroyed: one of two waiters succeeds");
  check_sem_rounds(2, [](uint32_t sem) { ipc::semaphore_destroy(sem); }, 0, 2,
                   "semaphore destroyed: its waiters are terminated");

  {
    struct sigaction sa {};
    sa.sa_handler = [](int) {};
    sigaction(SIGUSR2, &sa, nullptr);
    static uint32_t sem;
    static std::atomic<bool> done;
    int bad = 0;
    for (int i = 0; i < 100; ++i) {
      sem = ipc::semaphore_create(0);
      done = false;
      pthread_t t;
      if (pthread_create(&t, nullptr, [](void*) -> void* {
            uint64_t r = ipc::semaphore_wait(sem, 3000000000ll);
            done = true;
            return reinterpret_cast<void*>(r);
          }, nullptr) != 0)
        fatal("msgtest: no thread");
      while (ipc::semaphore_waiters(sem) < 1) usleep(50);
      while (!done) { pthread_kill(t, SIGUSR2); usleep(50); }
      void* r;
      pthread_join(t, &r);
      ipc::semaphore_signal(sem, false);
      bad += reinterpret_cast<uint64_t>(r) != 14 || ipc::semaphore_wait(sem, 0) != 0;
      ipc::semaphore_destroy(sem);
    }
    check(bad == 0, "a wait interrupted by a POSIX signal is aborted, and the next takes the semaphore's");
  }

  
  
  
  
  {
    static std::atomic<int> handler_state{0};  
    static std::atomic<uint64_t> answer{0};
    static uint32_t sem;
    struct sigaction old {};
    struct sigaction sa {};
    sa.sa_handler = [](int) {
      handler_state.store(1);
      while (handler_state.load() != 2) sched_yield();
    };
    sigaction(SIGUSR2, &sa, &old);
    for (int i = 0; i < 66000; ++i) {
      uint32_t s = ipc::semaphore_create(0);
      if (!s || ipc::semaphore_destroy(s) != 0) fatal("msgtest: semaphore churn");
    }
    sem = ipc::semaphore_create(0);
    const uint32_t id = static_cast<uint32_t>(ipc::kobject_key(sem, mig::Kobj::kSemaphore));
    answer.store(0xdead);
    pthread_t t;
    if (pthread_create(&t, nullptr, [](void*) -> void* {
          answer.store(ipc::semaphore_wait(sem, 3000000000ll));
          return nullptr;
        }, nullptr) != 0) fatal("msgtest: no thread");
    while (ipc::semaphore_waiters(sem) < 1) usleep(50);
    
    pthread_kill(t, SIGUSR2);
    while (handler_state.load() != 1) usleep(50);
    ipc::semaphore_signal(sem, false);
    ipc::semaphore_destroy(sem);
    
    for (int i = 0; i < 70000; ++i) {
      uint32_t s = ipc::semaphore_create(0);
      bool same = static_cast<uint32_t>(ipc::kobject_key(s, mig::Kobj::kSemaphore)) == id;
      ipc::semaphore_destroy(s);
      if (same) break;
    }
    handler_state.store(2);
    pthread_join(t, nullptr);
    check(answer.load() == 0, "a signaled semaphore destroyed under its waiter keeps the signal");
    sigaction(SIGUSR2, &old, nullptr);
  }

  
  {
    static std::atomic<int> batch_hits{0}, single_hits{0};
    static std::atomic<uint64_t> last_cookie{0};
    ipc::set_ready_batch_hook([](const uint64_t* cookies, int count) {
      if (count > 0) last_cookie.store(cookies[count - 1], std::memory_order_release);
      batch_hits.fetch_add(count, std::memory_order_release);
    });
    uint32_t pset = ipc::port_allocate(3);
    uint32_t m1 = ipc::port_allocate(1);
    uint32_t m2 = ipc::port_allocate(1);
    ipc::port_insert_member(m1, pset);
    ipc::port_insert_member(m2, pset);
    ipc::set_ready_hook(pset, [](uint64_t) { single_hits.fetch_add(1, std::memory_order_release); },
                        0xfeedfaceULL);

    trap::Ctx ctx{};
    for (uint32_t dest : {m1, m1, m2}) {
      uint8_t msg[24] = {};
      uint32_t bits = 20, sz = sizeof msg, id = 0x1111;
      memcpy(msg, &bits, 4);
      memcpy(msg + 4, &sz, 4);
      memcpy(msg + 8, &dest, 4);
      memcpy(msg + 20, &id, 4);
      ipc::MsgArgs a{};
      a.options = 1;
      a.bits = bits;
      a.send_size = sz;
      a.remote = dest;
      a.id = id;
      a.buf = reinterpret_cast<uint64_t>(msg);
      check(ipc::mach_msg(ctx, a) == ipc::MACH_MSG_SUCCESS, "send to pset member");
    }
    for (int w = 0; w < 50 && batch_hits.load(std::memory_order_acquire) == 0; ++w) usleep(2000);
    check(batch_hits.load(std::memory_order_acquire) >= 1 &&
              last_cookie.load(std::memory_order_acquire) == 0xfeedfaceULL,
          "batch ready hook delivered port-set readiness");
    check(single_hits.load(std::memory_order_acquire) == 0,
          "single ready hook unused while a batch hook is set");

    uint8_t rcv[64] = {};
    uint32_t osz = 0, omember = 0;
    bool omore = false;
    check(ipc::receive_into(pset, 2, reinterpret_cast<uint64_t>(rcv), sizeof rcv, &osz, &omember,
                            &omore) == 0 &&
              omember == m1 && omore,
          "receive_into reports first member and remaining queue state");
    check(ipc::receive_into(pset, 2, reinterpret_cast<uint64_t>(rcv), sizeof rcv, &osz, &omember,
                            &omore) == 0 &&
              omember == m1 && omore,
          "receive_into reports second member and remaining queue state");
    check(ipc::receive_into(pset, 2, reinterpret_cast<uint64_t>(rcv), sizeof rcv, &osz, &omember,
                            &omore) == 0 &&
              omember == m2 && !omore,
          "receive_into reports final member and drained state");
    ipc::clear_ready_hook(pset, 0xfeedfaceULL);
  }

  {
    constexpr uint64_t kHz = 24000000ull;
    auto mono_ms = []() {
      struct timespec ts;
      clock_gettime(CLOCK_MONOTONIC, &ts);
      return static_cast<uint64_t>(ts.tv_sec) * 1000ull + static_cast<uint64_t>(ts.tv_nsec) / 1000000ull;
    };
    uint32_t t1 = ipc::mk_timer_create();
    uint32_t t2 = ipc::mk_timer_create();
    check(t1 != 0 && t2 != 0, "create mk_timers");

    g_test_abs_time.store(100 * kHz, std::memory_order_release);
    check(ipc::mk_timer_arm(t1, 160 * kHz) == 0, "arm long timer before suspend");
    usleep(20000);
    g_test_abs_time.store(220 * kHz, std::memory_order_release);
    check(ipc::mk_timer_arm(t2, 220 * kHz + kHz / 100) == 0, "arm short timer after full suspend");
    usleep(15000);
    g_test_abs_time.store(220 * kHz + kHz / 50, std::memory_order_release);
    bool fired = false;
    for (int w = 0; w < 100; ++w) {
      uint32_t sz = 0;
      if (ipc::peek(t2, &sz) && sz > 0) { fired = true; break; }
      usleep(5000);
    }
    check(fired, "short timer after suspend fires promptly despite stale deadline");
    uint8_t drain[128];
    uint32_t osz = 0;
    ipc::receive_into(t1, 2 | 0x100 , reinterpret_cast<uint64_t>(drain), sizeof drain, &osz);
    ipc::receive_into(t2, 2 | 0x100 , reinterpret_cast<uint64_t>(drain), sizeof drain, &osz);

    g_test_abs_time.store(300 * kHz, std::memory_order_release);
    check(ipc::mk_timer_arm(t1, 300 * kHz + (kHz / 5)) == 0, "arm 200ms timer before partial suspend");
    usleep(20000);
    uint64_t t_arm = mono_ms();
    g_test_abs_time.store(300 * kHz + (kHz * 150 / 1000), std::memory_order_release);
    check(ipc::mk_timer_arm(t2, 300 * kHz + (kHz * 230 / 1000)) == 0, "arm timer after partial suspend");
    usleep(85000);
    g_test_abs_time.store(300 * kHz + (kHz * 235 / 1000), std::memory_order_release);
    fired = false;
    for (int w = 0; w < 40; ++w) {
      uint32_t sz = 0;
      if (ipc::peek(t2, &sz) && sz > 0) { fired = true; break; }
      usleep(2000);
    }
    uint64_t elapsed_ms = mono_ms() - t_arm;
    check(fired && elapsed_ms < 160, "partial-suspend skew wakes on CLOCK_MONOTONIC bound");
    ipc::mk_timer_destroy(t1);
    ipc::mk_timer_destroy(t2);
  }

  if (failures) {
    fprintf(stderr, "msgtest: %d failed\n", failures);
    return 1;
  }
  printf("msgtest: all ok\n");
  return 0;
}
