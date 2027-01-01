// SPDX-License-Identifier: GPL-3.0-or-later

#include "threads.h"
#include "workqueue_pending.h"

#include <linux/futex.h>
#include <pthread.h>
#include <sched.h>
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

#include "cpu_topo.h"
#include "darwin.h"
#include "log.h"
#include "signals.h"
#include "trap.h"
#include "vm.h"
#include "ipc.h"
#include "lock.h"
#include "kevent.h"
#include "shm.h"
#include "start_boost.h"
#include "start_order.h"

namespace idroid::threads {

Registration g_reg;
bool g_qos_nice = true;
int g_max_active_constrained_override = 0;
int g_fail_worker_create_count = 0;

namespace {
int g_base_nice = 0, g_min_nice = 0;
bool g_nice_usable = false;
thread_local int32_t t_nice = INT32_MIN;
thread_local uint32_t t_qos_state = 0;

int32_t self_tid() { return static_cast<int32_t>(syscall(SYS_gettid)); }

void apply_nice_tid(int32_t tid, int32_t* cached, int delta) {
  if (!g_nice_usable) return;
  const int32_t was = cached ? __atomic_load_n(cached, __ATOMIC_RELAXED) : INT32_MIN;
  const bool background = delta == qos_nice::kNiceBackground;
  if (start_boost::g_background_util && (was == INT32_MIN || background != (was == qos_nice::kNiceBackground))) {
    const int saved = errno;
    start_boost::sys_set_background(tid, background);
    errno = saved;
  }
  const int target = qos_nice::target_nice(g_base_nice, g_min_nice, delta);
  const int eff = target - g_base_nice;
  if (cached && __atomic_load_n(cached, __ATOMIC_RELAXED) == eff) return;
  const int saved = errno;
  if (setpriority(PRIO_PROCESS, static_cast<id_t>(tid), target) == 0) {
    if (cached) __atomic_store_n(cached, eff, __ATOMIC_RELAXED);
  } else if ((errno == EACCES || errno == EPERM) && target < g_base_nice &&
             (!cached || __atomic_load_n(cached, __ATOMIC_RELAXED) != 0) &&
             setpriority(PRIO_PROCESS, static_cast<id_t>(tid), qos_nice::clamp_nice(g_base_nice)) == 0) {
    if (cached) __atomic_store_n(cached, 0, __ATOMIC_RELAXED);
  }
  errno = saved;
}

int nice_delta(uint32_t state) {
  const int delta = qos_nice::effective_nice_delta(state);
  if (start_order::goes_last() && delta < qos_nice::kNiceLast) return qos_nice::kNiceLast;
  return start_order::goes_first() && delta > qos_nice::kNiceUserInteractive ? qos_nice::kNiceUserInteractive : delta;
}

template <typename Fn>
void update_thread_nice(ThreadHost* th, int32_t tid, Fn&& mutate) {
  if (!th) {
    t_qos_state = mutate(t_qos_state);
    apply_nice_tid(tid, &t_nice, qos_nice::effective_nice_delta(t_qos_state));
    return;
  }
  while (__atomic_exchange_n(&th->nice_lock, 1, __ATOMIC_ACQUIRE) != 0) sched_yield();
  th->qos_policy_state = mutate(th->qos_policy_state);
  apply_nice_tid(tid, &th->nice_delta, nice_delta(th->qos_policy_state));
  __atomic_store_n(&th->nice_lock, 0, __ATOMIC_RELEASE);
}

void qos_nice_reset_state(uint32_t state) {
  update_thread_nice(self_thread(), self_tid(), [state](uint32_t) { return state; });
}

void qos_nice_reset_worker(uint32_t qos) {
  qos_nice_reset_state(qos_nice::pack_state(qos, false, false));
}
}

void qos_nice_init() {
  errno = 0;
  const int base = getpriority(PRIO_PROCESS, 0);
  if (base == -1 && errno) return;
  struct rlimit rl = {};
  if (getrlimit(RLIMIT_NICE, &rl) != 0) return;
  const int min_nice = (rl.rlim_cur == RLIM_INFINITY || rl.rlim_cur >= 40) ? -20
                       : rl.rlim_cur > 0 ? 20 - static_cast<int>(rl.rlim_cur) : 20;
  g_base_nice = base;
  g_min_nice = min_nice;
  g_nice_usable = g_qos_nice && min_nice <= base;
  if (g_nice_usable) g_nice_reset_new_thread = [] { qos_nice_reset_self(); };
  if (g_qos_nice && min_nice > base)
    logf("ikernel: QoS niceness off: RLIMIT_NICE %ld would not let a thread back to nice %d",
         static_cast<long>(rl.rlim_cur), base);
}

void qos_nice_reset_self(uint32_t initial_qos) {
  t_nice = INT32_MIN;
  t_qos_state = qos_nice::pack_state(initial_qos, false, false);
  ThreadHost* th = self_thread();
  if (th) { th->qos_policy_state = t_qos_state; th->nice_delta = INT32_MIN; th->nice_lock = 0; }
  apply_nice_tid(self_tid(), th ? &th->nice_delta : &t_nice,
                 th ? nice_delta(t_qos_state) : qos_nice::effective_nice_delta(t_qos_state));
}

void qos_nice_apply_again() {
  each_live_thread([](ThreadHost* th) { update_thread_nice(th, th->host_tid, [](uint32_t st) { return st; }); });
}

void qos_nice_set_self(qos_nice::SetSelfAction act) {
  update_thread_nice(self_thread(), self_tid(),
                     [act](uint32_t st) { return qos_nice::apply_set_self_state(st, act); });
}
void qos_nice_apply(uint32_t qos) {
  update_thread_nice(self_thread(), self_tid(),
                     [qos](uint32_t st) { return qos_nice::apply_policy_state(st, {0, qos_nice::PolicyOp::kSetQos, qos}); });
}
void qos_nice_background(bool bg) {
  update_thread_nice(self_thread(), self_tid(), [bg](uint32_t st) {
    return qos_nice::apply_policy_state(st, {0, qos_nice::PolicyOp::kSetBackground, bg ? 1u : 0u});
  });
}

bool qos_nice_apply_policy(uint32_t port, qos_nice::PolicyAction act) {
  return thread_with_port(port, [](ThreadHost* th, void* ctx) {
    const auto a = *static_cast<const qos_nice::PolicyAction*>(ctx);
    update_thread_nice(th, th == self_thread() ? self_tid() : th->host_tid,
                       [a](uint32_t st) { return qos_nice::apply_policy_state(st, a); });
  }, &act);
}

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
  uint32_t sigmask = 0;
  uint32_t initial_policy_state = 0;
  sem_t* ready = nullptr;
  bool suspended = false;
  bool whole_state = false;
  GuestState state{};
};
std::atomic<uint32_t> g_worker_open_signals{0};
void park_until_request(Worker* w);
GuestRegs wq_idle_regs(const Worker* w);
bool wq_start_regs(Worker* w, uint32_t flags, GuestRegs* r);
void sync_worker_port(ThreadHost* th, Worker* w);

std::atomic<int> g_starting_workers{0};

void store_thread_port(uint64_t tsd, uint32_t port) {
  if (!trap::copy_out(tsd + g_reg.mach_thread_self_offset, &port, sizeof port))
    logf("ikernel: thread port %#x: no memory at its TSD %#llx", port, (unsigned long long)tsd);
}

void fill_startup_regs(ThreadHost* th, const GuestRegs& r) {
  memset(&th->fast_uc, 0, sizeof th->fast_uc);
  memset(th->fast_q, 0, sizeof th->fast_q);
  th->fast_fpsr = 0;
  th->fast_fpcr = 0;
  auto& m = th->fast_uc.uc_mcontext;
  for (int i = 0; i < 8; ++i) m.regs[i] = r.x[i];
  m.regs[18] = r.x18;
  m.sp = r.sp;
  m.pc = r.pc;
}

void fill_startup_state(ThreadHost* th, const GuestState& st) {
  memset(&th->fast_uc, 0, sizeof th->fast_uc);
  memset(th->fast_q, 0, sizeof th->fast_q);
  th->fast_fpsr = 0;
  th->fast_fpcr = 0;
  auto& m = th->fast_uc.uc_mcontext;
  for (int i = 0; i < 29; ++i) m.regs[i] = st.x[i];
  m.regs[29] = st.fp;
  m.regs[30] = st.lr;
  m.sp = st.sp;
  m.pc = st.pc;
  m.pstate = st.cpsr;
}

void* host_thread_main(void* arg) {
  Start s = *static_cast<Start*>(arg);
  delete static_cast<Start*>(arg);
  ThreadHost* th = thread_prepare();
  if (s.worker) --g_starting_workers;
  guest_signals_set_mask(th, s.worker ? kWorkerSigmask : s.sigmask);
  th->pthread_made = !s.whole_state;
  if (!s.worker) qos_nice_reset_state(s.initial_policy_state);
  if (s.whole_state) {
    s.state.x[18] = 0;
    th->tsd = 0;
    fill_startup_state(th, s.state);
  } else if (s.worker) {
    GuestRegs idle = wq_idle_regs(s.worker);
    th->tsd = idle.x18;
    fill_startup_regs(th, idle);
  } else {
    th->tsd = s.regs.x18;
    fill_startup_regs(th, s.regs);
  }
  thread_startup_enter(th);
  const bool hold = s.suspended && thread_registered(th);
  if (hold) {
    __atomic_store_n(&th->unstarted, 1, __ATOMIC_RELEASE);
    __atomic_fetch_add(&th->suspend_count, 1, __ATOMIC_SEQ_CST);
  }
  __atomic_store_n(&th->thread_port_key, s.port_key, __ATOMIC_RELEASE);
  __atomic_store_n(&th->thread_port, s.port, __ATOMIC_RELEASE);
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
  if (s.whole_state) {
    if (s.ready) sem_post(s.ready);
    wait_task_hold();
    thread_startup_leave(th);
    idroid_enter_guest_state(&s.state.x[0]);
  }
  th->tsd = s.regs.x18;
  store_thread_port(s.regs.x18, th->thread_port);
  if (s.ready) sem_post(s.ready);
  for (int32_t c; hold && (c = __atomic_load_n(&th->suspend_count, __ATOMIC_SEQ_CST)) > 0;) {
    end_if_terminating();
    futex(&th->suspend_count, FUTEX_WAIT_PRIVATE, c);
  }
  if (hold) thread_mark_started(th);
  wait_task_hold();
  thread_startup_leave(th);
  idroid_enter_guest_regs(&s.regs.x[0]);
}

constexpr uint64_t kWqStackSize = 512 * 1024;
constexpr uint64_t kPthreadTOffset = 12 * 1024;

constexpr uint64_t kKeventListLen = 16, kKevSize = 72, kKeventDataSize = 32 * 1024;
std::atomic<bool> g_kevent_requested[2];
std::atomic<bool> g_manager_busy{false};

struct Worker {
  uint64_t stack_base;
  uint64_t map_size = 0;
  uint32_t port;
  uint64_t port_key = 0;
  std::atomic<uint32_t> wake{0};
  std::atomic<uint32_t> waking{0};
  Request req{};
  Worker* next_idle = nullptr;
  uint64_t serving_wl = 0;
  bool is_manager = false;
  bool constrained = false;
  bool blocked = false;
};

struct WakeBatch {
  Worker* workers[64];
  int count = 0;

  static void wake_one(Worker* w) {
    w->wake.store(1, std::memory_order_release);
    futex(&w->wake, FUTEX_WAKE_PRIVATE, 1);
    w->waking.fetch_sub(1, std::memory_order_release);
  }

  void push(Worker* w) {
    if (count < 64) workers[count++] = w;
    else wake_one(w);
  }

  void flush() {
    for (int i = 0; i < count; ++i) wake_one(workers[i]);
    count = 0;
  }
};

Lock g_wq_lock;
bool g_exec_draining = false;
Worker* g_idle = nullptr;
std::atomic<uint32_t> g_parks{0};
constexpr int kMaxWorkers = 4096;
int g_nworkers = 0;

constexpr int kMaxConstrained = 64;
constexpr int kMaxThreads = 512;
int g_constrained = 0;
std::atomic<int> g_active_constrained{0};
constinit PendingRequests g_pending{};
constinit EventOverflow<kevent::kMaxKqs> g_event_overflow{};
std::atomic<int> g_npending_atomic{0};

int max_active_constrained() {
  int cap = g_max_active_constrained_override > 0 ? g_max_active_constrained_override
                                                  : cpu_topo::info().total;
  if (cap < 2) cap = 2;
  if (cap > kMaxConstrained) cap = kMaxConstrained;
  return cap;
}

void publish_pending() {
  g_npending_atomic.store(g_pending.size() + g_event_overflow.size(), std::memory_order_seq_cst);
}

bool take_pending(Request& rq) {
  if (!g_pending.size() && !g_event_overflow.size()) return false;
  const bool allow = g_constrained < kMaxConstrained &&
                     g_active_constrained.load(std::memory_order_seq_cst) < max_active_constrained();
  const bool found = g_event_overflow.pop(g_pending, allow, rq, g_kevent_requested);
  publish_pending();
  return found;
}

Request request_from_priority(uint64_t pp) {
  const auto q = qos_nice::decode_workq_request_qos(pp);
  uint32_t f = 0x00040000  | 0x00004000  | (q.upcall_qos & 0xfff);
  if (pp & qos_nice::kPrioOvercommitFlag) f |= kFlagOvercommit;
  if (pp & qos_nice::kPrioCooperativeFlag) f |= 0x01000000;
  return Request{.upcall_flags = f, .wl_id = 0, .sched_qos = q.sched_qos};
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
      if (!w.is_manager) {
        bool expected = false;
        if (!g_manager_busy.compare_exchange_strong(expected, true)) {
          g_kevent_requested[1].store(false);
          return false;
        }
      }
      const_cast<Worker&>(w).serving_wl = ~0ull;
      const_cast<Worker&>(w).is_manager = true;
      g_kevent_requested[1].store(false);
      n = kevent::workq_collect(changes, nchanges, list, data, kKeventDataSize, &left, true);
      if (n <= 0) {
        const_cast<Worker&>(w).serving_wl = 0;
        const_cast<Worker&>(w).is_manager = false;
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
  r.x[4] = flags | 0x00200000  | (reuse ? 0x00020000  : 0);
  r.x18 = self + g_reg.tsd_offset;
  *out = r;
  qos_nice_reset_worker((flags & 0x00004000 ) ? w.req.sched_qos : 0);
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
  w->map_size = size;
  w->port = ipc::kobject_port(mig::Kobj::kThread, 0);
  w->port_key = ipc::kobject_key(w->port, mig::Kobj::kThread);
  ++g_nworkers;
  return w;
}

void start_worker(const Request& rq, WakeBatch* batch) {
  if (g_exec_draining) return;
  const bool constrained = rq.constrained();
  const int max_act = max_active_constrained();
  if (constrained && (g_constrained >= kMaxConstrained ||
                      g_active_constrained.load(std::memory_order_seq_cst) >= max_act)) {
    if (g_pending.push(rq)) {
      publish_pending();
      if (g_constrained < kMaxConstrained &&
          g_active_constrained.load(std::memory_order_seq_cst) < max_act) {
        g_pending.undo_constrained_push();
        publish_pending();
      } else {
        return;
      }
    } else {
      logf("ikernel: workqueue: constrained request dropped (queue full)");
      return;
    }
  }
  if (!g_idle && g_nworkers >= kMaxThreads) {
    if (g_event_overflow.push(g_pending, rq))
      publish_pending();
    else if (rq.upcall_flags & kFlagKevent)
      logf("ikernel: workqueue: unexpected duplicate event reservation");
    return;
  }
  if (constrained) {
    ++g_constrained;
    g_active_constrained.fetch_add(1, std::memory_order_seq_cst);
  }
  if (Worker* w = g_idle) {
    g_idle = w->next_idle;
    w->constrained = constrained;
    w->blocked = false;
    w->req = rq;
    w->waking.fetch_add(1, std::memory_order_relaxed);
    batch->push(w);
    return;
  }
  Worker* w = new_worker();
  if (!w) {
    if (constrained) {
      --g_constrained;
      g_active_constrained.fetch_sub(1, std::memory_order_seq_cst);
    }
    logf("ikernel: workqueue: no worker available");
    return;
  }
  const uint32_t init_port = w->port;
  auto* s = new Start{{}, init_port, w->port_key};
  s->kevent_flags = rq.upcall_flags;
  s->worker = w;
  w->constrained = constrained;
  w->blocked = false;
  w->req = rq;
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
  pthread_attr_setstacksize(&attr, 64 * 1024);
  pthread_t t;
  int create_err = 0;
  if (g_fail_worker_create_count > 0) {
    --g_fail_worker_create_count;
    create_err = EAGAIN;
  } else {
    ++g_starting_workers;
    create_err = create_guest_thread(&t, &attr, host_thread_main, s);
    if (create_err) --g_starting_workers;
  }
  if (create_err != 0) {
    delete s;
    if (constrained) {
      --g_constrained;
      g_active_constrained.fetch_sub(1, std::memory_order_seq_cst);
    }
    ipc::kobject_destroy(w->port);
    ipc::port_deallocate(w->port);
    vm::deallocate(w->stack_base, w->map_size);
    --g_nworkers;
    delete w;
    logf("ikernel: workqueue: thread failed");
    pthread_attr_destroy(&attr);
    return;
  }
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
      if (cur_key && cur_key == th->thread_port_key) {
        cur = th->thread_port;
        w->port_key = cur_key;
      } else {
        cur = ipc::kobject_port(mig::Kobj::kThread, 0);
        w->port_key = ipc::kobject_key(cur, mig::Kobj::kThread);
      }
    }
    __atomic_store_n(&th->thread_port_key, w->port_key, __ATOMIC_RELEASE);
    __atomic_store_n(&th->thread_port, cur, __ATOMIC_RELEASE);
  }
  if (old_port != cur) {
    if (w->serving_wl && !w->is_manager)
      kevent::workloop_rebind_thread(w->serving_wl, old_port, cur);
    w->port = cur;
  }
}

void park_until_request(Worker* w) {
  t_constrained_worker = false;
  uint32_t park;
  {
    Hold h(g_wq_lock);
    if (w->constrained) {
      --g_constrained;
      if (!w->blocked) g_active_constrained.fetch_sub(1, std::memory_order_seq_cst);
      w->constrained = false;
      w->blocked = false;
    }
    if (take_pending(w->req)) {
      const bool c = w->req.constrained();
      if (c) {
        ++g_constrained;
        g_active_constrained.fetch_add(1, std::memory_order_seq_cst);
      }
      w->constrained = c;
      w->blocked = false;
      t_constrained_worker = c;
      return;
    }
    w->wake.store(0, std::memory_order_release);
    w->next_idle = g_idle;
    g_idle = w;
    park = g_parks.load(std::memory_order_relaxed) + 1;
    g_parks.store(park, std::memory_order_relaxed);
  }
  while (!w->wake.load(std::memory_order_acquire)) {
    end_if_terminating();
    if (!shm::spin_for_change(shm::SpinSite::kWorker, 0, &w->wake, 0, nullptr, &g_parks, park))
      futex(&w->wake, FUTEX_WAIT_PRIVATE, 0);
  }
  t_constrained_worker = w->constrained;
}

void wake_pending_after_block() {
  const int saved_errno = errno;
  WakeBatch batch;
  {
    Hold h(g_wq_lock);
    if (!g_idle && g_nworkers >= kMaxThreads) {
      errno = saved_errno;
      return;
    }
    Request rq;
    if (take_pending(rq)) start_worker(rq, &batch);
  }
  batch.flush();
  errno = saved_errno;
}

void blocking_enter_impl(bool* active) {
  Worker* w = t_worker;
  if (!w || !w->constrained || w->blocked) return;
  w->blocked = true;
  *active = true;
  g_active_constrained.fetch_sub(1, std::memory_order_seq_cst);
  if (__builtin_expect(g_npending_atomic.load(std::memory_order_seq_cst) > 0, 0))
    wake_pending_after_block();
}

void blocking_leave_impl(bool active) {
  if (!active) return;
  Worker* w = t_worker;
  if (!w || !w->blocked) return;
  w->blocked = false;
  if (w->constrained) g_active_constrained.fetch_add(1, std::memory_order_seq_cst);
}

struct BlockingHookInit {
  BlockingHookInit() {
    g_blocking_enter = blocking_enter_impl;
    g_blocking_leave = blocking_leave_impl;
  }
} g_blocking_hook_init;

GuestRegs wq_idle_regs(const Worker* w) {
  const uint64_t self = w->stack_base + kWqStackSize + vm::kPage + kPthreadTOffset;
  GuestRegs r{};
  r.pc = g_reg.wqthread;
  r.x[0] = self;
  r.x[1] = w->port;
  r.x[2] = w->stack_base + vm::kPage;
  r.sp = self & ~15ull;
  r.x18 = self + g_reg.tsd_offset;
  return r;
}

bool wq_start_regs(Worker* w, uint32_t flags, GuestRegs* r) {
  t_constrained_worker = w->constrained;
  if (!flags) flags = w->req.upcall_flags;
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
  store_thread_port(r.x18, c.th->thread_port);
}

bool park_worker(trap::Ctx& c, uint64_t changes, int nchanges, bool kevent_thread, bool workloop = false) {
  Worker* w = t_worker;
  if (!w || !c.th) return false;
  sync_worker_port(c.th, w);
  const uint32_t closed = c.th->guest_sigmask | (kWorkerSigmask & ~g_worker_open_signals.load());
  if (closed != c.th->guest_sigmask) guest_signals_set_mask(c.th, closed);
  ipc::thread_set_voucher_by_key(w->port_key, 0);
  GuestRegs r;
  if (workloop) {
    if (wq_regs(*w, w->req.upcall_flags | kFlagWorkloop | kFlagKevent, true, &r, changes, nchanges)) {
      restart(c, r);
      return true;
    }
    w->serving_wl = 0;
    w->is_manager = false;
    while (true) {
      park_until_request(w);
      sync_worker_port(c.th, w);
      if (wq_regs(*w, w->req.upcall_flags, true, &r)) break;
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
  restart(c, r);
  return true;
}

}

void workloop_request(uint64_t id, int32_t qos) {
  const auto q = qos_nice::decode_workq_request_qos(static_cast<uint32_t>(qos));
  ILOG(kTrap, "  workq: workloop %#llx request qos %u (sched %u)",
       (unsigned long long)id, q.upcall_qos, q.sched_qos);
  WakeBatch batch;
  {
    Hold h(g_wq_lock);
    Request rq{.upcall_flags = 0x00040000 | 0x00004000 | q.upcall_qos | kFlagKevent | kFlagWorkloop,
               .wl_id = id,
               .sched_qos = q.sched_qos};
    start_worker(rq, &batch);
  }
  batch.flush();
}

int active_constrained_count() { return g_active_constrained.load(std::memory_order_seq_cst); }

int worker_count() {
  Hold h(g_wq_lock);
  return g_nworkers;
}

static void reset_workers() {
  t_worker = nullptr;
  t_constrained_worker = false;
  qos_nice_reset_self();
  g_starting_workers.store(0);
  g_idle = nullptr;
  g_nworkers = 0;
  g_constrained = 0;
  g_active_constrained.store(0, std::memory_order_relaxed);
  g_pending.clear();
  g_event_overflow.clear();
  g_npending_atomic.store(0, std::memory_order_relaxed);
  g_kevent_requested[0].store(false);
  g_kevent_requested[1].store(false);
  g_manager_busy.store(false);
}

void reset_after_fork() {
  new (&g_wq_lock) Lock();
  g_exec_draining = false;
  reset_workers();
  threads_retired_reset();
}

int allow_worker_signals(uint32_t mask) {
  if (mask & ~kWorkerSigmask) return darwin::EINVAL_;
  g_worker_open_signals.fetch_or(mask);
  return 0;
}

void registered() {
  Hold h(g_wq_lock);
  g_exec_draining = false;
}

void kill_others() {
  {
    Hold h(g_wq_lock);
    g_exec_draining = true;
  }
  for (int tries = 0; tries < 2000; ++tries) {
    if (stop_exec_siblings() && !g_starting_workers.load() && stop_exec_siblings()) {
      Hold h(g_wq_lock);
      reset_workers();
      return;
    }
    usleep(2000);
  }
  fatal("exec: threads of the old image did not exit");
}

void kevent_request(bool manager) {
  if (manager && g_manager_busy.load()) return;
  if (g_kevent_requested[manager].load()) return;
  WakeBatch batch;
  {
    Hold h(g_wq_lock);
    if (g_exec_draining || g_kevent_requested[manager].exchange(true)) return;
    ILOG(kTrap, "  workq: kevent request%s", manager ? " (manager)" : "");
    Request rq{};
    if (manager) {
      rq.upcall_flags = 0x00040000 | kFlagKevent | kFlagManager;
    } else {
      rq.upcall_flags = 0x00040000 | 0x00004000 | qos_nice::kQosDefault | kFlagKevent;
      rq.sched_qos = qos_nice::kQosDefault;
    }
    start_worker(rq, &batch);
  }
  batch.flush();
}

namespace {
int start(Start* s) {
  sem_t ready;
  if (sem_init(&ready, 0, 0)) {
    int err = errno;
    delete s;
    return err;
  }
  s->ready = &ready;
  if (ThreadHost* cur = current_thread()) s->sigmask = cur->guest_sigmask;
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
  pthread_attr_setstacksize(&attr, 64 * 1024);
  pthread_t t;
  int err = create_guest_thread(&t, &attr, host_thread_main, s);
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
}

int spawn(const GuestRegs& r, uint32_t port, bool suspended, uint32_t initial_policy_state) {
  auto* s = new Start{r, port, ipc::kobject_key(port, mig::Kobj::kThread)};
  s->initial_policy_state = initial_policy_state;
  s->suspended = suspended;
  return start(s);
}

int spawn_state(const GuestState& st, uint32_t port) {
  auto* s = new Start{GuestRegs{}, port, ipc::kobject_key(port, mig::Kobj::kThread)};
  s->whole_state = true;
  s->state = st;
  return start(s);
}

trap::Sys bsdthread_create(trap::Ctx& c, const uint64_t* a) {
  uint32_t flags = static_cast<uint32_t>(a[4]);
  if (!(flags & 0x01000000)) return trap::Sys::fail(darwin::EINVAL_);
  const bool suspended = flags & 0x20000000u;
  const uint32_t init_state = qos_nice::decode_bsdthread_create_state(flags);
  flags &= ~0x20000000u;
  flags |= 0x10000000;
  const uint64_t tsd_base = a[3] + g_reg.tsd_offset;
  const uint64_t port_slot = tsd_base + g_reg.mach_thread_self_offset;
  uint64_t sig = 0;
  uint32_t saved_port = 0;
  if (!a[3] || !trap::copy_in(&sig, a[3], sizeof sig) ||
      !trap::copy_in(&saved_port, port_slot, sizeof saved_port) ||
      !trap::copy_out(port_slot, &saved_port, sizeof saved_port))
    return trap::Sys::fail(darwin::EFAULT_);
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
  r.x18 = tsd_base;
  ILOG(kTrap, "  bsdthread_create: port %#x pthread %#llx sig %#llx flags %#x", port,
       (unsigned long long)a[3], (unsigned long long)sig, flags);
  if (int err = spawn(r, port, suspended, init_state)) {
    ipc::kobject_destroy(port);
    ipc::port_deallocate(port);
    return trap::Sys::fail(darwin::err(err));
  }
  return trap::Sys::ok(a[3]);
}

void finish_exiting_worker(Worker* w) {
  if (!w) return;
  const bool was_manager = w->is_manager;
  bool was_constrained = false;
  {
    Hold h(g_wq_lock);
    if (w->constrained) {
      was_constrained = true;
      --g_constrained;
      if (!w->blocked) g_active_constrained.fetch_sub(1, std::memory_order_seq_cst);
      w->constrained = false;
      w->blocked = false;
    }
    if (g_nworkers > 0) --g_nworkers;
  }
  if (was_constrained) t_constrained_worker = false;
  if (was_manager) {
    g_manager_busy.store(false, std::memory_order_release);
    if (kevent::workq_pending(true)) kevent_request(true);
  }
  if (g_npending_atomic.load(std::memory_order_seq_cst) > 0) wake_pending_after_block();
  while (w->waking.load(std::memory_order_acquire) != 0) sched_yield();
  delete w;
}

trap::Sys bsdthread_terminate(trap::Ctx& c, const uint64_t* a) {
  if (a[0] && a[1]) vm::deallocate(a[0], a[1]);
  if (a[3]) ipc::semaphore_signal(static_cast<uint32_t>(a[3]), false);
  uint64_t own_key = c.th ? __atomic_load_n(&c.th->thread_port_key, __ATOMIC_ACQUIRE) : 0;
  if (!own_key && c.th && c.th->thread_port)
    own_key = ipc::kobject_key(c.th->thread_port, mig::Kobj::kThread);
  if (own_key) ipc::kobject_destroy_key(own_key);
  if (a[2]) {
    const uint32_t kthport = static_cast<uint32_t>(a[2]);
    if (!own_key) ipc::kobject_destroy(kthport);
    ipc::port_deallocate(kthport);
  }
  if (gettid() == getpid()) {
    guest_signals_set_mask(c.th, ~0u);
    while (true) {
      end_if_terminating();
      shm::wait_for_signal();
    }
  }
  if (Worker* w = t_worker) {
    t_worker = nullptr;
    finish_exiting_worker(w);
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
      Request rq = request_from_priority(a[3]);
      WakeBatch batch;
      {
        Hold h(g_wq_lock);
        for (int i = 0; i < n; ++i) start_worker(rq, &batch);
      }
      batch.flush();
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
