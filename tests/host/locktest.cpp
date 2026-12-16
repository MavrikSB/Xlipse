

#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include <sys/mman.h>

#include "../../kernel/bsd_lock.h"
#include "../../kernel/commpage.h"
#include "../../kernel/darwin.h"
#include "../../kernel/proc.h"
#include "../../kernel/shm.h"
#include "../../kernel/vm.h"

static std::atomic<int> g_recoveries{0};

namespace idroid {
void logf(const char* fmt, ...) {
  if (fmt && strstr(fmt, "recovered a lock")) g_recoveries.fetch_add(1, std::memory_order_relaxed);
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc('\n', stderr);
}
[[noreturn]] void fatal(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc('\n', stderr);
  abort();
}
}

using namespace idroid;

struct Shared {
  shm::Lock lock;
  uint64_t counter;
  std::atomic<uint32_t> held;
};

static double now() {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec + ts.tv_nsec / 1e9;
}

struct DFlock {
  int64_t start, len;
  int32_t pid;
  int16_t type, whence;
};
enum : int16_t { kRead = 1, kUnlock = 2, kWrite = 3 };
enum : int { kGetlk = 7, kSetlk = 8, kSetlkwTimeout = 10,
             kOfdSetlk = 90, kOfdGetlk = 92, kOfdSetlkwTimeout = 93 };

static DFlock* g_lock_buf;

static trap::Sys guest_lock(int fd, int cmd, DFlock& df) {
  memcpy(g_lock_buf, &df, sizeof df);
  trap::Sys r = trap::do_fcntl_lock(fd, cmd, reinterpret_cast<uint64_t>(g_lock_buf));
  memcpy(&df, g_lock_buf, sizeof df);
  return r;
}



static void check_timeout(int fd, int cmd, int& failures) {
  const timespec timeout{0, 750000};
  memcpy(g_lock_buf + 1, &timeout, sizeof timeout);
  DFlock df{120, 1, 0, kWrite, SEEK_SET};
  const double start = now();
  const auto r = guest_lock(fd, cmd, df);
  const double elapsed = now() - start;

  const bool ok = r.err == darwin::ETIMEDOUT_ && elapsed >= timeout.tv_nsec / 1e9;
  printf("timed lock %d: %s (err %d, %.1f us)\n", cmd, ok ? "ok" : "FAILED", r.err, elapsed * 1e6);
  if (!ok) failures++;
}



struct Found {
  int16_t type;
  int32_t pid;
  int64_t start, len;
};

static void check_query(const char* what, const char* path, int fd, int cmd, DFlock df,
                        Found want, int& failures) {
  fflush(stdout);
  pid_t c = fork();
  if (c == 0) {
    int qfd = path ? open(path, O_RDWR) : fd;
    trap::Sys r = guest_lock(qfd, cmd, df);
    bool ok = r.err == 0 && df.type == want.type;
    if (want.type != kUnlock)
      ok = ok && df.pid == want.pid && df.start == want.start && df.len == want.len;
    printf("%s: %s (err %d, type %d, pid %d, %lld+%lld)\n", what, ok ? "ok" : "FAILED", r.err,
           df.type, df.pid, (long long)df.start, (long long)df.len);
    fflush(stdout);
    _exit(ok ? 0 : 1);
  }
  int st = 0;
  waitpid(c, &st, 0);
  if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) failures++;
}

int main() {
  shm::init();
  Shared* s = shm::make<Shared>();
  int failures = 0;

  timespec before, after;
  clock_gettime(CLOCK_MONOTONIC_RAW, &before);
  const auto start = commpage::absolute_time();
  usleep(100000);
  const auto elapsed = commpage::absolute_time() - start;
  clock_gettime(CLOCK_MONOTONIC_RAW, &after);
  const double wall = after.tv_sec - before.tv_sec + (after.tv_nsec - before.tv_nsec) / 1e9;
  const double guest = double(elapsed) / commpage::frequency();
  printf("clock: reported %llu Hz, selected %llu Hz, guest %.6f s, host %.6f s\n",
         (unsigned long long)commpage::reported_frequency(),
         (unsigned long long)commpage::host_frequency(), guest, wall);
  if (guest < wall * 0.98 || guest > wall * 1.02) failures++;

  constexpr int kProcs = 8, kRounds = 200000;
  for (int p = 0; p < kProcs; ++p)
    if (fork() == 0) {
      for (int i = 0; i < kRounds; ++i) {
        shm::Hold h(s->lock);
        s->counter++;
      }
      _exit(0);
    }
  while (wait(nullptr) > 0) {}
  printf("exclusion: counter %llu of %d\n", (unsigned long long)s->counter, kProcs * kRounds);
  failures += s->counter != static_cast<uint64_t>(kProcs) * kRounds;

  pid_t owner = fork();
  if (owner == 0) {
    s->lock.lock();
    s->held.store(1);
    pause();
    _exit(0);
  }
  while (!s->held.load()) usleep(1000);
  s->counter = 0;
  pid_t waiters[3];
  for (pid_t& w : waiters)
    if ((w = fork()) == 0) {
      {
        shm::Hold h(s->lock);
        s->counter++;
      }
      _exit(0);
    }
  usleep(300 * 1000);
  printf("while the owner lives: %llu lockers got in\n", (unsigned long long)s->counter);
  failures += s->counter != 0;
  double t = now();
  kill(owner, SIGKILL);
  for (pid_t w : waiters) {
    int st;
    waitpid(w, &st, 0);
  }
  printf("after the owner is killed: %llu of 3 lockers got in, %.2f s\n", (unsigned long long)s->counter, now() - t);
  failures += s->counter != 3;
  waitpid(owner, nullptr, 0);

  proc::init_first(1);
  void* buf = mmap(reinterpret_cast<void*>(vm::kGuestLo), vm::kPage, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  g_lock_buf = static_cast<DFlock*>(buf);
  if (buf == MAP_FAILED || !vm::range_in_guest(reinterpret_cast<uint64_t>(buf), sizeof(DFlock))) {
    printf("no guest memory at %p: FAILED\n", buf);
    failures++;
  } else {
    char name[64] = "/tmp/locktestXXXXXX";
    int fd = mkstemp(name);
    if (fd < 0) {
      snprintf(name, sizeof name, "/data/local/tmp/locktestXXXXXX");
      fd = mkstemp(name);
    }
    DFlock held{10, 20, 0, kWrite, SEEK_SET};
    if (fd < 0 || guest_lock(fd, kSetlk, held).err) {
      printf("F_SETLK: FAILED\n");
      failures++;
    } else {
      check_query("F_GETLK: a held lock's type, range and owner's guest pid", nullptr, fd,
                  kGetlk, DFlock{0, 0, 0, kRead, SEEK_SET}, {kWrite, 1, 10, 20}, failures);
      DFlock unlocked{0, 0, 0, kUnlock, SEEK_SET};
      guest_lock(fd, kSetlk, unlocked);
      int ofd = open(name, O_RDWR);
      DFlock ofd_held{0, 0, 0, kWrite, SEEK_SET};
      if (guest_lock(ofd, kOfdSetlk, ofd_held).err) {
        printf("F_OFD_SETLK: FAILED\n");
        failures++;
      } else {
        check_query("F_OFD_GETLK: no process named for an OFD lock", name, ofd, kOfdGetlk,
                    DFlock{0, 0, 0, kRead, SEEK_SET}, {kWrite, -1, 0, 0}, failures);
        check_timeout(fd, kSetlkwTimeout, failures);
        check_timeout(fd, kOfdSetlkwTimeout, failures);
        guest_lock(ofd, kOfdSetlk, unlocked);
      }
      check_query("F_GETLK: no lock when nothing holds one", nullptr, fd, kGetlk,
                  DFlock{0, 0, 0, kRead, SEEK_SET}, {kUnlock, 0, 0, 0}, failures);
      close(ofd);
    }
    if (fd >= 0) {
      close(fd);
      unlink(name);
    }
  }

  bool refill_ok = true;
  for (int trial = 0; trial < 8; ++trial) {
    fflush(stdout);
    pid_t runner = fork();
    if (runner == 0) {
      shm::init();
      auto* go = static_cast<std::atomic<uint32_t>*>(
          mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0));
      if (go == MAP_FAILED) _exit(2);
      go->store(0, std::memory_order_relaxed);
      void* pad = shm::alloc((8ull << 30) - 8192 - 16);
      if (!pad) _exit(2);
      pid_t racers[4];
      for (int i = 0; i < 4; ++i) {
        if ((racers[i] = fork()) == 0) {
          while (!go->load(std::memory_order_acquire)) {}
          void* p = shm::alloc(512);
          if (!p) _exit(1);
          static_cast<volatile uint8_t*>(p)[0] = 0x5a;
          _exit(0);
        }
      }
      go->store(1, std::memory_order_release);
      int ok_children = 0;
      for (pid_t r : racers) {
        int st = 0;
        waitpid(r, &st, 0);
        if (WIFEXITED(st) && WEXITSTATUS(st) == 0) ok_children++;
      }
      munmap(go, 4096);
      _exit(ok_children == 4 ? 0 : 1);
    }
    int st = 0;
    waitpid(runner, &st, 0);
    if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) refill_ok = false;
  }
  if (!refill_ok) failures++;
  printf("near-capacity concurrent refill: %s\n", refill_ok ? "ok" : "FAILED");

  s->lock.lock();
  s->lock.unlock();

  const char* must_protect[] = {
      "/System/Library/PrivateFrameworks/SkyLight.framework/Versions/A/Resources/WindowServer",
      "/usr/libexec/hidd",
      "/usr/libexec/opendirectoryd",
      "/usr/libexec/diskarbitrationd",
      "/System/Library/CoreServices/logind",
      "/System/Library/CoreServices/iconservicesd",
      "/System/Library/CoreServices/launchservicesd",
      "/System/Library/Frameworks/CoreServices.framework/Versions/A/Frameworks/CarbonCore.framework/Versions/A/Support/coreservicesd",
      "/usr/libexec/secinitd",
      "/System/Library/Frameworks/LocalAuthentication.framework/Support/coreauthd",
      "/usr/libexec/amfid",
      "/usr/libexec/pboard",
      "/usr/libexec/xpcproxy",
      "/usr/sbin/coreaudiod",
      "/usr/libexec/idroid-dns",
  };
  for (const char* p : must_protect) {
    if (!proc::is_protected_daemon(p)) {
      printf("protected_daemon(%s): FAILED (expected true)\n", p);
      failures++;
    }
  }
  const char* may_shed[] = {
      nullptr,
      "",
      "/usr/libexec/some_noncore_helper",
      "/System/Library/PrivateFrameworks/Foo.framework/XPCServices/bar",
  };
  for (const char* p : may_shed) {
    if (proc::is_protected_daemon(p)) {
      printf("protected_daemon(%s): FAILED (expected false)\n", p ? p : "null");
      failures++;
    }
  }

  if (!proc::is_early_shed_appex("/Applications/Weather.app/PlugIns/WeatherWidget.appex/WeatherWidget") ||
      !proc::is_early_shed_appex("/System/Library/ExtensionKit/Extensions/CollectionsPoster.appex/CollectionsPoster") ||
      !proc::is_early_shed_appex("/System/Library/PrivateFrameworks/Wallpaper.framework/PlugIns/WallpaperExtension.appex/WallpaperExtension") ||
      !proc::is_early_shed_appex("/Applications/Clock.app/PlugIns/ClockComplication.appex/ClockComplication")) {
    printf("is_early_shed_appex(widget/poster/wallpaper/complication): FAILED (expected true)\n");
    failures++;
  }
  if (proc::is_early_shed_appex(nullptr) ||
      proc::is_early_shed_appex("") ||
      proc::is_early_shed_appex("/Applications/iDroidAssistant.app/PlugIns/Share.appex/Share") ||
      proc::is_early_shed_appex("/Applications/iDroidAssistant.app/PlugIns/Folder.appex/Folder") ||
      proc::is_early_shed_appex("/System/Library/Frameworks/WebKit.framework/XPCServices/com.apple.WebKit.WebContent.appex/com.apple.WebKit.WebContent") ||
      proc::is_early_shed_appex("/Applications/MobileSafari.app/MobileSafari")) {
    printf("is_early_shed_appex(interactive/webkit/app): FAILED (expected false)\n");
    failures++;
  }

  if (proc::should_shed_tier0(0, 0, 0, 0, 100)) {
    printf("should_shed_tier0(total_kb=0): FAILED (expected false)\n");
    failures++;
  }
  if (!proc::should_shed_tier0(16000000, 1600000, 0, 0, 0)) {
    printf("should_shed_tier0(pct=10%%): FAILED (expected true)\n");
    failures++;
  }

  if (proc::should_shed_tier0(16000000, 3520000, 16000000, 12000001, 17)) {
    printf("should_shed_tier0(swap_used=3999999 < 25%% + 17 appex at 22%% avail): FAILED (expected false)\n");
    failures++;
  }
  if (!proc::should_shed_tier0(16000000, 3520000, 16000000, 12000000, 17)) {
    printf("should_shed_tier0(swap_used=4000000 == 25%% + 17 appex at 22%% avail): FAILED (expected true)\n");
    failures++;
  }
  if (proc::should_shed_tier0(15447572, 3423420, 16777212, 4600000, 16)) {
    printf("should_shed_tier0(ZRAM 78%% but <=16 appex): FAILED (expected false)\n");
    failures++;
  }

  {
    const proc::ShedLevels big = proc::shed_levels(15447572);
    const proc::ShedLevels mid = proc::shed_levels(11300000);
    if (big.ondemand_pct != 12 || big.interactive_pct != 12 || big.severe_pct != 6 ||
        mid.ondemand_pct != 12 || mid.interactive_pct != 12 || mid.severe_pct != 6) {
      printf("shed_levels(16 GB, 12 GB): FAILED (expected the original 12/12/6)\n");
      failures++;
    }
    const proc::ShedLevels small = proc::shed_levels(7594836);
    if (small.ondemand_pct != 17 || small.interactive_pct != 12 || small.severe_pct != 9) {
      printf("shed_levels(8 GB): FAILED (got %ld/%ld/%ld, expected 17/12/9)\n", small.ondemand_pct,
             small.interactive_pct, small.severe_pct);
      failures++;
    }
    const proc::ShedLevels tiny = proc::shed_levels(3700000);
    if (tiny.ondemand_pct != 34 || tiny.severe_pct != 11) {
      printf("shed_levels(4 GB): FAILED (got %ld/%ld, expected 34/11: severe stays under 12)\n",
             tiny.ondemand_pct, tiny.severe_pct);
      failures++;
    }



    const char* widget = "/private/var/containers/Bundle/Application/X/Weather.app/PlugIns/WeatherWidget.appex/WeatherWidget";
    const char* share = "/private/var/containers/Bundle/Application/X/iDroid.app/PlugIns/Share.appex/Share";
    const char* folder = "/Applications/Files.app/PlugIns/Folder.appex/Folder";
    const char* webkit = "/System/Library/ExtensionKit/Extensions/com.apple.WebKit.WebContent.appex/com.apple.WebKit.WebContent";
    const char* daemon = "/usr/libexec/duetexpertd";
    const char* app = "/Applications/MobileSafari.app/MobileSafari";
    struct {
      const char* path;
      long pct;
      int want;
    } cases[] = {
        {widget, 15, 0}, {share, 15, -1}, {folder, 15, -1}, {webkit, 15, -1}, {daemon, 15, -1},
        {share, 11, 0},  {folder, 11, 0}, {webkit, 11, -1}, {daemon, 11, -1},
        {webkit, 8, 1},  {daemon, 8, 1},  {app, 8, -1},     {widget, 8, 0},
    };
    for (const auto& c : cases) {
      int got = proc::shed_tier(c.path, c.pct, small);
      if (got != c.want) {
        printf("shed_tier(8 GB, %ld%%, %s): FAILED (got %d, expected %d)\n", c.pct, c.path, got, c.want);
        failures++;
      }
    }

    if (proc::shed_tier(webkit, 8, big) != -1 || proc::shed_tier(webkit, 5, big) != 1) {
      printf("shed_tier(16 GB, WebKit at 8%% and 5%%): FAILED\n");
      failures++;
    }
  }

  if (!proc::should_shed_tier0(7594836, 1139225, 0, 0, 0)) {
    printf("should_shed_tier0(8 GB, 15%%): FAILED (expected true)\n");
    failures++;
  }

  if (proc::should_shed_tier0(15447572, 2317135, 0, 0, 0)) {
    printf("should_shed_tier0(16 GB, 15%%): FAILED (expected false)\n");
    failures++;
  }
  if (!proc::should_shed_tier0(16000000, 3520000, 0, 0, 33)) {
    printf("should_shed_tier0(no swap + 33 appex at 22%% avail): FAILED (expected true)\n");
    failures++;
  }
  if (proc::should_shed_tier0(16000000, 3520000, 0, 0, 32)) {
    printf("should_shed_tier0(no swap + 32 appex at 22%% avail): FAILED (expected false)\n");
    failures++;
  }
  if (proc::should_shed_tier0(16000000, 5600000, 16000000, 8000000, 48)) {
    printf("should_shed_tier0(35%% avail): FAILED (expected false)\n");
    failures++;
  }




  struct QuiesceShared {
    shm::Lock outer;
    shm::Lock inner;
    shm::Lock blocked;
    uint64_t a;
    uint64_t b;
    std::atomic<uint32_t> ready;
    std::atomic<uint32_t> waiter_started;
    std::atomic<uint32_t> wake_word;
  };
  QuiesceShared* qs = shm::make<QuiesceShared>();
  const int recoveries_before = g_recoveries.load(std::memory_order_relaxed);
  constexpr int kExitRounds = 40;
  int quiesce_ok = 0;
  bool torn_state = false;
  double qt0 = now();
  for (int round = 0; round < kExitRounds; ++round) {
    qs->ready.store(0, std::memory_order_relaxed);
    qs->waiter_started.store(0, std::memory_order_relaxed);
    const uint64_t prev_a = qs->a;
    qs->blocked.lock();
    fflush(stdout);
    pid_t child = fork();
    if (child == 0) {
      shm::reset_after_fork();
      auto hammer = [](void* arg) -> void* {
        auto* st = static_cast<QuiesceShared*>(arg);
        bool signaled = false;
        while (true) {
          shm::Hold h1(st->outer);
          st->a++;
          {
            shm::Hold h2(st->inner);
            void* tmp = shm::alloc(64);
            shm::free(tmp);
            for (int k = 0; k < 256; ++k) asm volatile("yield");
          }
          st->b++;
          if (!signaled) {
            signaled = true;
            st->ready.fetch_add(1, std::memory_order_release);
          }
        }
        return nullptr;
      };
      auto waiter = [](void* arg) -> void* {
        auto* st = static_cast<QuiesceShared*>(arg);
        st->waiter_started.store(1, std::memory_order_release);
        shm::Hold hb(st->blocked);
        return nullptr;
      };
      pthread_t threads[4];
      for (int i = 0; i < 3; ++i) {
        if (pthread_create(&threads[i], nullptr, hammer, qs) != 0) _exit(2);
      }
      if (pthread_create(&threads[3], nullptr, waiter, qs) != 0) _exit(2);
      while (qs->ready.load(std::memory_order_acquire) < 3 ||
             qs->waiter_started.load(std::memory_order_acquire) == 0) {
        usleep(100);
      }
      usleep(500);
      shm::quiesce_others();
      _exit(0);
    }
    int st = 0;
    waitpid(child, &st, 0);
    qs->blocked.unlock();
    {
      shm::Hold h1(qs->outer);
      shm::Hold h2(qs->inner);
      void* p = shm::alloc(64);
      shm::free(p);
      if (qs->a != qs->b) torn_state = true;
      if (WIFEXITED(st) && WEXITSTATUS(st) == 0 && qs->a == qs->b && qs->a > prev_a) {
        quiesce_ok++;
      }
    }
  }
  const int quiesce_recoveries = g_recoveries.load(std::memory_order_relaxed) - recoveries_before;
  printf("quiesce_others: %d/%d rounds ok, %llu ops, torn=%d, recoveries=%d, %.2f s\n",
         quiesce_ok, kExitRounds, (unsigned long long)qs->a, torn_state ? 1 : 0,
         quiesce_recoveries, now() - qt0);
  if (quiesce_ok != kExitRounds || torn_state || quiesce_recoveries != 0) failures++;



  qs->ready.store(0, std::memory_order_relaxed);
  qs->wake_word.store(0, std::memory_order_relaxed);
  fflush(stdout);
  pid_t recv_proc = fork();
  if (recv_proc == 0) {
    while (qs->wake_word.load(std::memory_order_acquire) == 0) {
      if (!shm::wait(&qs->wake_word, 0, 2000000000LL)) _exit(1);
    }
    _exit(qs->wake_word.load(std::memory_order_acquire) == 1 ? 0 : 1);
  }
  pid_t send_proc = fork();
  if (send_proc == 0) {
    auto deferred_sender = [](void* arg) -> void* {
      auto* st = static_cast<QuiesceShared*>(arg);
      st->outer.lock();
      st->ready.store(1, std::memory_order_release);
      usleep(3000);
      {
        shm::QuiesceGuard guard;
        st->outer.unlock();
        usleep(2000);
        st->wake_word.store(1, std::memory_order_release);
        shm::futex_wake_all(&st->wake_word);
      }
      return nullptr;
    };
    pthread_t th;
    if (pthread_create(&th, nullptr, deferred_sender, qs) != 0) _exit(2);
    while (qs->ready.load(std::memory_order_acquire) == 0) usleep(100);
    shm::quiesce_others();
    _exit(0);
  }
  int send_st = 0, recv_st = 0;
  waitpid(send_proc, &send_st, 0);
  waitpid(recv_proc, &recv_st, 0);
  const bool deferred_ok = WIFEXITED(send_st) && WEXITSTATUS(send_st) == 0 &&
                           WIFEXITED(recv_st) && WEXITSTATUS(recv_st) == 0 &&
                           qs->wake_word.load(std::memory_order_acquire) == 1;
  printf("quiesce_guard deferred wake: %s\n", deferred_ok ? "ok" : "FAILED");
  if (!deferred_ok) failures++;



  const int relay_recoveries_before = g_recoveries.load(std::memory_order_relaxed);
  constexpr int kRelayRounds = 12;
  int relay_ok = 0;
  for (int round = 0; round < kRelayRounds; ++round) {
    qs->waiter_started.store(0, std::memory_order_relaxed);
    qs->ready.store(0, std::memory_order_relaxed);
    qs->blocked.lock();
    fflush(stdout);
    pid_t exiting = fork();
    if (exiting == 0) {
      shm::reset_after_fork();
      auto blocked_sib = [](void* arg) -> void* {
        auto* st = static_cast<QuiesceShared*>(arg);
        st->waiter_started.store(1, std::memory_order_release);
        shm::Hold hb(st->blocked);
        return nullptr;
      };
      pthread_t th;
      if (pthread_create(&th, nullptr, blocked_sib, qs) != 0) _exit(2);
      while (qs->waiter_started.load(std::memory_order_acquire) == 0) usleep(100);
      usleep(2000);
      shm::quiesce_others();
      usleep(3000);
      _exit(0);
    }
    pid_t survivor = fork();
    if (survivor == 0) {
      shm::reset_after_fork();
      const int child_rec_before = g_recoveries.load(std::memory_order_relaxed);
      qs->ready.store(1, std::memory_order_release);
      {
        shm::Hold hb(qs->blocked);
        qs->a++;
        qs->b++;
      }
      _exit(g_recoveries.load(std::memory_order_relaxed) == child_rec_before ? 0 : 3);
    }
    while (qs->waiter_started.load(std::memory_order_acquire) == 0 ||
           qs->ready.load(std::memory_order_acquire) == 0) {
      usleep(100);
    }
    usleep(3000);
    qs->blocked.unlock();
    int est = 0, sst = 0;
    waitpid(exiting, &est, 0);
    waitpid(survivor, &sst, 0);
    {
      shm::Hold hb(qs->blocked);
    }
    if (WIFEXITED(est) && WEXITSTATUS(est) == 0 && WIFEXITED(sst) && WEXITSTATUS(sst) == 0) {
      relay_ok++;
    }
  }
  const int relay_recoveries = g_recoveries.load(std::memory_order_relaxed) - relay_recoveries_before;
  printf("quiesce wake relay: %d/%d rounds ok, recoveries=%d\n",
         relay_ok, kRelayRounds, relay_recoveries);
  if (relay_ok != kRelayRounds || relay_recoveries != 0 || qs->a != qs->b) failures++;


  const uint64_t before_reset = qs->a;
  bool reset_ok = false;
  fflush(stdout);
  pid_t mid = fork();
  if (mid == 0) {
    shm::quiesce_others();
    pid_t grand = fork();
    if (grand == 0) {
      shm::reset_after_fork();
      {
        shm::Hold h(qs->outer);
        qs->a++;
        qs->b++;
      }
      _exit(0);
    }
    int gst = 0;
    waitpid(grand, &gst, 0);
    _exit(WIFEXITED(gst) && WEXITSTATUS(gst) == 0 ? 0 : 1);
  }
  int mst = 0;
  waitpid(mid, &mst, 0);
  const int reset_rec_before = g_recoveries.load(std::memory_order_relaxed);
  {
    shm::Hold h(qs->outer);
  }
  reset_ok = WIFEXITED(mst) && WEXITSTATUS(mst) == 0 &&
             qs->a == before_reset + 1 && qs->a == qs->b &&
             g_recoveries.load(std::memory_order_relaxed) == reset_rec_before;
  printf("reset_after_fork: %s\n", reset_ok ? "ok" : "FAILED");
  if (!reset_ok) failures++;

  printf(failures ? "FAILED\n" : "done\n");
  return failures != 0;
}
