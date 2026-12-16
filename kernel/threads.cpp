

#include "threads.h"

#include <linux/futex.h>
#include <pthread.h>
#include <semaphore.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <atomic>
#include <new>
#include <cerrno>
#include <climits>
#include <cstring>
#include <ctime>

#include "darwin.h"
#include "cpu_topo.h"
#include "log.h"
#include "signals.h"
#include "vm.h"
#include "ipc.h"
#include "lock.h"
#include "kevent.h"


namespace idroid::threads {

Registration g_reg;
bool g_qos_nice = true;

namespace {
int g_base_nice = 0;
bool g_nice_usable = false;
thread_local int t_nice = INT_MIN;

void set_nice_delta(int delta) {
  if (!g_nice_usable || delta == t_nice) return;
  if (setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), g_base_nice + delta) == 0) t_nice = delta;
}
}

void qos_nice_init() {
  errno = 0;
  const int base = getpriority(PRIO_PROCESS, 0);
  if (base == -1 && errno) return;

  struct rlimit rl = {};
  if (getrlimit(RLIMIT_NICE, &rl) != 0) return;
  const bool back = rl.rlim_cur == RLIM_INFINITY || 20 - static_cast<long>(rl.rlim_cur) <= base;
  g_base_nice = base;
  g_nice_usable = g_qos_nice && back;
  if (g_qos_nice && !back)
    logf("ikernel: QoS niceness off: RLIMIT_NICE %ld would not let a thread back to nice %d",
         static_cast<long>(rl.rlim_cur), base);
}




constexpr int kNiceBackground = 6, kNiceUtility = 2;

void qos_nice_apply(uint32_t qos) {
  set_nice_delta(qos == 1 || qos == 2 ? kNiceBackground : qos == 3 ? kNiceUtility : 0);
}

void qos_nice_background(bool background) { set_nice_delta(background ? kNiceBackground : 0); }

namespace {

long futex(void* addr, int op, int val, const struct timespec* ts = nullptr) {
  return futex_call(addr, op, val, ts);
}

struct Worker;
thread_local Worker* t_worker = nullptr;
struct Start {
  GuestRegs regs;
  uint32_t port;
  uint64_t port_key = 0;
  uint32_t kevent_flags = 0;
  Worker* worker = nullptr;
  bool has_base_mask = false;
  cpu_set_t base_mask{};
  int base_nice = 0;
  int8_t create_tier = 1;
  uint32_t sigmask = 0;
  sem_t* ready = nullptr;
  bool suspended = false;
};
void park_until_request(Worker* w);
bool wq_start_regs(Worker* w, uint32_t flags, GuestRegs* r);
void sync_worker_port(ThreadHost* th, Worker* w);

void* host_thread_main(void* arg) {
  Start s = *static_cast<Start*>(arg);
  delete static_cast<Start*>(arg);
  if (s.has_base_mask) {
    cpu_topo::set_thread_baseline(s.base_mask, s.base_nice);
    if (!s.worker) cpu_topo::apply_tier(s.create_tier);
  }
  ThreadHost* th = thread_prepare();
  guest_signals_set_mask(th, s.sigmask);
  __atomic_store_n(&th->thread_port, s.port, __ATOMIC_RELEASE);
  __atomic_store_n(&th->thread_port_key, s.port_key, __ATOMIC_RELEASE);
  ILOG(kTrap, "  thread port %#x is host tid %d", s.port, th->host_tid);


  if (!s.worker) qos_nice_apply(0);
  if (s.worker) {
    t_worker = s.worker;
    bool first = true;
    while (!wq_start_regs(s.worker, s.kevent_flags, &s.regs)) {
      park_until_request(s.worker);
      sync_worker_port(th, s.worker);
      first = false;
      s.kevent_flags = 0;
    }
    (void)first;
  }
  th->tsd = s.regs.x18;
  *reinterpret_cast<uint32_t*>(s.regs.x18 + g_reg.mach_thread_self_offset) = th->thread_port;




  const bool hold = s.suspended && thread_registered(th);
  if (hold) __atomic_store_n(&th->suspend_count, 1, __ATOMIC_SEQ_CST);
  if (s.ready) sem_post(s.ready);
  for (int32_t c; hold && (c = __atomic_load_n(&th->suspend_count, __ATOMIC_SEQ_CST)) > 0;)
    futex(&th->suspend_count, FUTEX_WAIT_PRIVATE, c);
  idroid_enter_guest_regs(&s.regs.x[0]);
}

constexpr uint64_t kWqStackSize = 512 * 1024;
constexpr uint64_t kPthreadTOffset = 12 * 1024;

struct Request {
  uint32_t upcall_flags;
  uint64_t wl_id = 0;
};
constexpr uint32_t kFlagWorkloop = 0x00400000;
constexpr uint32_t kFlagKevent = 0x00080000;
constexpr uint32_t kFlagManager = 0x00100000;
constexpr uint64_t kKeventListLen = 16, kKevSize = 72, kKeventDataSize = 32 * 1024;
std::atomic<bool> g_kevent_requested[2];
std::atomic<bool> g_manager_busy{false};

struct Worker {
  uint64_t stack_base;
  uint32_t port;
  uint64_t port_key = 0;
  std::atomic<int> wake{0};
  Request req{};
  Worker* next_idle = nullptr;
  uint64_t serving_wl = 0;
  bool constrained = false;
};

Lock g_wq_lock;
Worker* g_idle = nullptr;
constexpr int kMaxWorkers = 4096;
int g_nworkers = 0;

constexpr int kMaxConstrained = 64;
constexpr int kMaxThreads = 512;
int g_constrained = 0;
constexpr int kMaxPending = 1024;
Request g_pending[kMaxPending];
int g_npending = 0;

bool is_constrained(const Request& rq) {
  return !(rq.upcall_flags & (0x00010000 | kFlagKevent | kFlagWorkloop | kFlagManager));
}

uint32_t upcall_from_priority(uint64_t pp) {
  uint32_t qos_bits = static_cast<uint32_t>((pp >> 8) & 0x3fff);
  uint32_t qos = qos_bits ? static_cast<uint32_t>(__builtin_ctz(qos_bits)) + 1 : 4;
  uint32_t f = 0x00040000 | 0x00004000 | (qos & 0xfff);
  if (pp & 0x80000000ull) f |= 0x00010000;
  if (pp & 0x08000000ull) f |= 0x01000000;
  return f;
}

bool wq_regs(const Worker& w, uint32_t flags, bool reuse, GuestRegs* out, uint64_t changes = 0,
             int nchanges = 0) {
  uint64_t self = w.stack_base + kWqStackSize + vm::kPage + kPthreadTOffset;
  GuestRegs r{};
  r.pc = g_reg.wqthread;
  r.x[0] = self;
  r.x[1] = w.port;
  r.x[2] = w.stack_base + vm::kPage;
  r.x[3] = 0;
  r.x[5] = 0;
  r.sp = self & ~15ull;
  if (flags & kFlagWorkloop) {
    uint64_t list = self - kKeventListLen * kKevSize;
    uint64_t data = list - kKeventDataSize - 16;
    uint64_t left = 0;
    uint64_t id = w.serving_wl ? w.serving_wl : w.req.wl_id;
    int n = kevent::workloop_collect(id, changes, nchanges, list, data, kKeventDataSize, &left,
                                     reuse && w.serving_wl == id, w.port);
    if (n <= 0) {
      const_cast<Worker&>(w).serving_wl = 0;
      return false;
    }
    const_cast<Worker&>(w).serving_wl = id;
    r.x[3] = list;
    r.x[5] = static_cast<uint64_t>(n);
    r.sp = (data + left) & ~15ull;
  } else if (flags & kFlagKevent) {
    bool manager = flags & kFlagManager;
    uint64_t list = self - kKeventListLen * kKevSize;
    uint64_t data = list - kKeventDataSize;
    uint64_t left = 0;
    int n;
    if (manager) {
      if (w.serving_wl != ~0ull) {
        bool expected = false;
        if (!g_manager_busy.compare_exchange_strong(expected, true)) {
          g_kevent_requested[1].store(false);
          return false;
        }
      }
      const_cast<Worker&>(w).serving_wl = ~0ull;
      g_kevent_requested[1].store(false);
      n = kevent::workq_collect(changes, nchanges, list, data, kKeventDataSize, &left, true);
      if (n <= 0) {
        const_cast<Worker&>(w).serving_wl = 0;
        g_manager_busy.store(false);
        if (kevent::workq_pending(true)) kevent_request(true);
        return false;
      }
    } else {
      g_kevent_requested[0].store(false);
      bool pending;
      n = kevent::workq_collect(changes, nchanges, list, data, kKeventDataSize, &left, false, &pending);
      if (pending) kevent_request(false);
      if (n <= 0) return false;
    }
    r.x[3] = list;
    r.x[5] = static_cast<uint64_t>(n);
    r.sp = (data + left) & ~15ull;
  } else if (nchanges) {
    kevent::workq_apply(changes, nchanges);
  }
  r.x[4] = flags | 0x00200000 | (reuse ? 0x00020000 : 0);
  r.x18 = self + g_reg.tsd_offset;
  *out = r;


  qos_nice_apply((flags & 0x00004000 ) ? (flags & 0xfff) : 0);
  return true;
}

Worker* new_worker() {
  uint64_t size = kWqStackSize + vm::kPage + kPthreadTOffset + g_reg.pthread_size;
  uint64_t base = 0x170000000ull;
  if (g_nworkers >= kMaxWorkers) return nullptr;
  if (vm::map_anon(&base, size, 0, 1 , 3) != 0) return nullptr;
  vm::protect(base, vm::kPage, 0);
  auto* w = new Worker;
  w->stack_base = base;
  w->port = ipc::kobject_port(mig::Kobj::kThread, 0);
  w->port_key = ipc::kobject_key(w->port, mig::Kobj::kThread);
  ++g_nworkers;
  return w;
}

void start_worker(const Request& rq) {
  bool constrained = is_constrained(rq);
  if (constrained && g_constrained >= kMaxConstrained) {
    if (g_npending < kMaxPending) g_pending[g_npending++] = rq;
    else logf("ikernel: workqueue: constrained request dropped (queue full)");
    return;
  }
  if (!g_idle && g_nworkers - (g_idle ? 1 : 0) >= kMaxThreads) {
    if (g_npending < kMaxPending) g_pending[g_npending++] = rq;
    return;
  }
  if (constrained) ++g_constrained;
  if (Worker* w = g_idle) {
    g_idle = w->next_idle;
    w->constrained = constrained;
    w->req = rq;
    w->wake.store(1, std::memory_order_release);
    futex(&w->wake, FUTEX_WAKE_PRIVATE, 1);
    return;
  }
  Worker* w = new_worker();
  if (!w) {
    if (constrained) --g_constrained;
    logf("ikernel: workqueue: no worker available");
    return;
  }
  const uint32_t init_port = w->port;
  auto* s = new Start{{}, init_port, w->port_key};
  s->kevent_flags = rq.upcall_flags;
  s->worker = w;
  s->has_base_mask = cpu_topo::capture_baseline(&s->base_mask, &s->base_nice);
  w->constrained = constrained;
  w->req = rq;
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
  pthread_attr_setstacksize(&attr, 64 * 1024);
  pthread_t t;
  if (create_host_thread(&t, &attr, host_thread_main, s) != 0) logf("ikernel: workqueue: thread failed");
  pthread_attr_destroy(&attr);
  ILOG(kTrap, "  workq: new worker port %#x flags %#x", init_port, rq.upcall_flags);
}

void sync_worker_port(ThreadHost* th, Worker* w) {
  uint32_t old_port = w->port;
  uint32_t cur = th->thread_port;
  uint64_t cur_key = cur ? ipc::kobject_key(cur, mig::Kobj::kThread) : 0;
  if (!w->port_key || cur_key != w->port_key) {
    cur = ipc::kobject_copyout_send(w->port_key, mig::Kobj::kThread);
    if (!cur) {
      if (cur_key && cur_key == __atomic_load_n(&th->thread_port_key, __ATOMIC_ACQUIRE)) {
        cur = th->thread_port;
        w->port_key = cur_key;
      } else {
        cur = ipc::kobject_port(mig::Kobj::kThread, 0);
        w->port_key = ipc::kobject_key(cur, mig::Kobj::kThread);
      }
    }
    __atomic_store_n(&th->thread_port, cur, __ATOMIC_RELEASE);
    __atomic_store_n(&th->thread_port_key, w->port_key, __ATOMIC_RELEASE);
  }
  if (old_port != cur) {
    if (w->serving_wl && w->serving_wl != ~0ull)
      kevent::workloop_rebind_thread(w->serving_wl, old_port, cur);
    w->port = cur;
  }
}

void park_until_request(Worker* w) {
  {
    Hold h(g_wq_lock);
    if (w->constrained) {
      --g_constrained;
      w->constrained = false;
    }
    for (int i = 0; i < g_npending; ++i) {
      bool c = is_constrained(g_pending[i]);
      if (c && g_constrained >= kMaxConstrained) continue;
      w->req = g_pending[i];
      for (int k = i + 1; k < g_npending; ++k) g_pending[k - 1] = g_pending[k];
      --g_npending;
      if (c) ++g_constrained;
      w->constrained = c;
      cpu_topo::forget_applied_tier();
      return;
    }
    w->wake.store(0);
    w->next_idle = g_idle;
    g_idle = w;
  }
  while (w->wake.load(std::memory_order_acquire) == 0) futex(&w->wake, FUTEX_WAIT_PRIVATE, 0);
  cpu_topo::forget_applied_tier();
}

bool wq_start_regs(Worker* w, uint32_t flags, GuestRegs* r) {
  if (!flags) flags = w->req.upcall_flags;
  uint32_t qos = (flags & 0x00004000) ? (flags & 0xfff) : ((flags & kFlagManager) ? 5 : 4);
  cpu_topo::apply_qos_cached(qos);
  return wq_regs(*w, flags, false, r);
}

void restart(trap::Ctx& c, const GuestRegs& r) {
  auto& m = c.uc->uc_mcontext;
  for (int i = 0; i < 31; ++i) m.regs[i] = 0;
  for (int i = 0; i < 8; ++i) m.regs[i] = r.x[i];
  m.regs[18] = r.x18;
  m.sp = r.sp;
  m.pc = r.pc;
  c.th->tsd = r.x18;
  *reinterpret_cast<uint32_t*>(r.x18 + g_reg.mach_thread_self_offset) = c.th->thread_port;
}

bool park_worker(trap::Ctx& c, uint64_t changes, int nchanges, bool kevent_thread, bool workloop = false) {
  Worker* w = t_worker;
  if (!w || !c.th) return false;
  sync_worker_port(c.th, w);
  GuestRegs r;
  if (workloop) {
    uint32_t wl_flags = w->req.upcall_flags | kFlagWorkloop | kFlagKevent;
    if (wq_regs(*w, wl_flags, true, &r, changes, nchanges)) {
      uint32_t qos = (wl_flags & 0x00004000) ? (wl_flags & 0xfff) : 4;
      cpu_topo::apply_qos_cached(qos);
      restart(c, r);
      return true;
    }
    w->serving_wl = 0;
    while (true) {
      park_until_request(w);
      sync_worker_port(c.th, w);
      if (wq_regs(*w, w->req.upcall_flags, true, &r)) break;
    }
    {
      uint32_t f = w->req.upcall_flags;
      uint32_t qos = (f & 0x00004000) ? (f & 0xfff) : ((f & kFlagManager) ? 5 : 4);
      cpu_topo::apply_qos_cached(qos);
    }
    restart(c, r);
    return true;
  }
  if (kevent_thread && wq_regs(*w, w->req.upcall_flags | kFlagKevent, true, &r, changes, nchanges)) {
    restart(c, r);
    return true;
  }
  if (!kevent_thread && nchanges) {
    GuestRegs ignored;
    wq_regs(*w, 0, true, &ignored, changes, nchanges);
  }
  while (true) {
    park_until_request(w);
    sync_worker_port(c.th, w);
    if (wq_regs(*w, w->req.upcall_flags, true, &r)) break;
  }
  {
    uint32_t f = w->req.upcall_flags;
    uint32_t qos = (f & 0x00004000) ? (f & 0xfff) : ((f & kFlagManager) ? 5 : 4);
    cpu_topo::apply_qos_cached(qos);
  }
  restart(c, r);
  return true;
}

}

void workloop_request(uint64_t id, int32_t qos) {
  uint32_t q = 4;
  uint32_t qos_bits = static_cast<uint32_t>((static_cast<uint32_t>(qos) >> 8) & 0x3fff);
  if (qos_bits) q = static_cast<uint32_t>(__builtin_ctz(qos_bits)) + 1;
  ILOG(kTrap, "  workq: workloop %#llx request qos %u", (unsigned long long)id, q);
  Hold h(g_wq_lock);
  Request rq{0x00040000 | 0x00004000 | q | kFlagKevent | kFlagWorkloop, id};
  start_worker(rq);
}

void reset_after_fork() {
  t_worker = nullptr;

  t_nice = INT_MIN;
  qos_nice_apply(0);
  new (&g_wq_lock) Lock();
  g_idle = nullptr;
  g_nworkers = 0;
  g_constrained = 0;
  g_npending = 0;
  g_kevent_requested[0].store(false);
  g_kevent_requested[1].store(false);
  g_manager_busy.store(false);
  threads_retired_reset();
}

void kill_others() {
  ILOG(kMissing, "execve: other threads of the old image are not stopped");
}

void kevent_request(bool manager) {
  if (manager && g_manager_busy.load()) return;
  bool expected = false;
  if (!g_kevent_requested[manager].compare_exchange_strong(expected, true)) return;
  ILOG(kTrap, "  workq: kevent request%s", manager ? " (manager)" : "");
  Hold h(g_wq_lock);
  start_worker(Request{manager ? (0x00040000 | kFlagKevent | kFlagManager)
                               : (0x00040000 | 0x00004000 | 4 | kFlagKevent)});
}

int spawn(const GuestRegs& r, uint32_t port, int8_t create_tier = 1, bool suspended = false) {
  sem_t ready;
  if (sem_init(&ready, 0, 0)) return errno;
  auto* s = new Start{r, port, ipc::kobject_key(port, mig::Kobj::kThread)};
  s->ready = &ready;
  s->create_tier = create_tier;
  s->suspended = suspended;
  s->has_base_mask = cpu_topo::capture_baseline(&s->base_mask, &s->base_nice);
  if (ThreadHost* cur = current_thread()) s->sigmask = cur->guest_sigmask;
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
  pthread_attr_setstacksize(&attr, 64 * 1024);
  pthread_t t;
  int err = create_host_thread(&t, &attr, host_thread_main, s);
  pthread_attr_destroy(&attr);
  if (err) {
    delete s;
  } else {



    while (sem_wait(&ready))
      if (errno != EINTR) fatal("waiting for guest thread");
  }
  sem_destroy(&ready);
  return err;
}

trap::Sys bsdthread_create(trap::Ctx& c, const uint64_t* a) {
  uint32_t flags = static_cast<uint32_t>(a[4]);
  const int8_t create_tier = cpu_topo::tier_for_create_flags(flags);
  const bool suspended = (flags & 0x20000000u) != 0;
  if (!(flags & 0x01000000)) return trap::Sys::fail(darwin::EINVAL_);
  flags &= ~0x20000000u;
  flags |= 0x10000000;
  uint32_t port = ipc::kobject_port(mig::Kobj::kThread, 0);
  GuestRegs r{};
  r.pc = g_reg.thread_start;
  r.x[0] = a[3];
  r.x[1] = port;
  r.x[2] = a[0];
  r.x[3] = a[1];
  r.x[4] = a[2];
  r.x[5] = flags;
  r.sp = a[2];
  r.x18 = a[3] + g_reg.tsd_offset;
  *reinterpret_cast<uint32_t*>(r.x18 + g_reg.mach_thread_self_offset) = port;
  ILOG(kTrap, "  bsdthread_create: port %#x pthread %#llx sig %#llx flags %#x", port,
       (unsigned long long)a[3], (unsigned long long)*reinterpret_cast<uint64_t*>(a[3]), flags);
  if (int err = spawn(r, port, create_tier, suspended)) {
    ipc::kobject_destroy(port);
    ipc::port_deallocate(port);
    return trap::Sys::fail(darwin::err(err));
  }
  return trap::Sys::ok(a[3]);
}

trap::Sys bsdthread_terminate(trap::Ctx& c, const uint64_t* a) {
  if (a[0] && a[1]) vm::deallocate(a[0], a[1]);
  if (a[3]) ipc::semaphore_signal(static_cast<uint32_t>(a[3]), false);
  if (a[2]) {
    ipc::kobject_destroy(static_cast<uint32_t>(a[2]));
    ipc::port_deallocate(static_cast<uint32_t>(a[2]));
  }
  if (gettid() == getpid()) {
    while (true) pause();
  }
  thread_retire();
  pthread_exit(nullptr);
}

trap::Sys workq_kernreturn(trap::Ctx& c, const uint64_t* a) {
  uint32_t op = static_cast<uint32_t>(a[0]);
  switch (op) {
    case 0x020:
    case 0x030: {
      int n = static_cast<int>(a[2]);
      Request rq{upcall_from_priority(a[3])};
      Hold h(g_wq_lock);
      for (int i = 0; i < n; ++i) start_worker(rq);
      return trap::Sys::ok();
    }
    case 0x004:
      if (!park_worker(c, 0, 0, false)) return trap::Sys::fail(darwin::EINVAL_);
      return trap::Sys::ok(c.x()[0], c.x()[1]);
    case 0x100:
      if (!park_worker(c, a[1], static_cast<int>(a[2]), false, true))
        return trap::Sys::fail(darwin::EINVAL_);
      return trap::Sys::ok(c.x()[0], c.x()[1]);
    case 0x040:
      if (!park_worker(c, a[1], static_cast<int>(a[2]), true))
        return trap::Sys::fail(darwin::EINVAL_);
      return trap::Sys::ok(c.x()[0], c.x()[1]);
    case 0x010:
    case 0x080:
    case 0x400:
      return trap::Sys::ok();
    case 0x200:
      return trap::Sys::ok(0);
    default:
      ILOG(kMissing, "workq_kernreturn op %#x", op);
      return trap::Sys::fail(darwin::ENOTSUP_);
  }
}

}
