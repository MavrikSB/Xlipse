// SPDX-License-Identifier: GPL-3.0-or-later
#include <sys/auxv.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/sysinfo.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstring>
#include <ctime>
#include <initializer_list>

#include "commpage.h"
#include "cpu_topo.h"
#include "log.h"
#include "signals.h"
#include "threads.h"
#include "quiescent.h"
#include "vm.h"

extern "C" __attribute__((visibility("hidden"))) uint64_t g_fast_time_boot_cnt = 0;
extern "C" __attribute__((visibility("hidden"))) uint64_t g_fast_time_mul_int = 0;
extern "C" __attribute__((visibility("hidden"))) uint64_t g_fast_time_mul_frac = 0;
extern "C" __attribute__((visibility("hidden"))) uint32_t g_fast_time_mode = 0;

namespace idroid::commpage {
namespace {

template <typename T>
void put(uint8_t* page, uint32_t off, T v) {
  memcpy(page + off, &v, sizeof v);
}

uint64_t cntvct() {
  uint64_t v;
  asm volatile("isb; mrs %0, cntvct_el0" : "=r"(v));
  return v;
}

const uint64_t host_rate = host_frequency();
const uint64_t boot_counter = cntvct();











constexpr uint32_t kQuiescentCounter = 0x180;




struct Shared {
  uint8_t page[vm::kPage];
  quiescent::Pace pace;
};
constexpr size_t kSharedSize = 2 * vm::kPage;
static_assert(sizeof(Shared) <= kSharedSize);


Shared* g_shared = nullptr;


uint64_t capabilities(int ncpu) {
  unsigned long hw = getauxval(AT_HWCAP), hw2 = getauxval(AT_HWCAP2);
  uint64_t c = 0x100  | 0x400  | 0x1000  | 0x2000  |
               0x20  | 0x80  | 0x800 ;
  c |= static_cast<uint64_t>(ncpu & 0xFF) << 16;
  if (ncpu == 1) c |= 0x8000;
  if (hw & HWCAP_FPHP) c |= 0x8;
  if (hw & HWCAP_ASIMDHP) c |= 0x200;
  if (hw & HWCAP_ASIMDFHM) c |= 0x4000;
  if (hw & HWCAP_AES) c |= 0x01000000;
  if (hw & HWCAP_ATOMICS) c |= 0x02000000;
  if (hw & HWCAP_CRC32) c |= 0x04000000;
  if (hw & HWCAP_SHA512) c |= 0x80000000ull;
  if (hw & HWCAP_SHA3) c |= 0x100000000ull;
  if (hw & HWCAP_FCMA) c |= 0x200000000ull;
  if (hw & HWCAP_FLAGM) c |= 0x10000000000ull;
  if (hw2 & HWCAP2_FLAGM2) c |= 0x20000000000ull;
  if (hw & HWCAP_ASIMDDP) c |= 0x40000000000ull;
  if (hw & HWCAP_ASIMDRDM) c |= 0x80000000000ull;
  if (hw & HWCAP_SB) c |= 0x200000000000ull;
  if (hw2 & HWCAP2_FRINT) c |= 0x400000000000ull;
  if (hw & HWCAP_LRCPC) c |= 0x1000000000000ull;
  if (hw & HWCAP_ILRCPC) c |= 0x2000000000000ull;
  if (hw & HWCAP_JSCVT) c |= 0x4000000000000ull;
  if (hw & HWCAP_PACA) c |= 0x8000000000000ull;
  if (hw & HWCAP_DCPOP) c |= 0x10000000000000ull;
  if (hw2 & HWCAP2_DCPODP) c |= 0x20000000000000ull;
  if (hw & HWCAP_USCAT) c |= 0x40000000000000ull;
  if (hw & HWCAP_DIT) c |= 0x200000000000000ull;

  return c;
}

}

uint64_t frequency() { return kFrequency; }

const Scale host_scale = make_scale(host_rate);

uint64_t absolute_time() {
  return kFrequency + scale_ticks(cntvct() - boot_counter, host_scale);
}

uint64_t wait_until(uint64_t deadline) {
  const uint64_t now = absolute_time();
  if (deadline <= now) return 0;
  const uint64_t ns = ticks_to_ns_saturating(deadline - now);
  const timespec ts = {static_cast<time_t>(ns / 1000000000), static_cast<long>(ns % 1000000000)};
  threads::BlockingGuard bg;
  if (nanosleep(&ts, nullptr) < 0 && errno == EINTR) return 14;
  return 0;
}

void update_fast_time(bool allow) {
  g_fast_time_boot_cnt = boot_counter;
  g_fast_time_mul_int = host_scale.mul_int;
  g_fast_time_mul_frac = host_scale.mul_frac;
  const uint32_t mode = (allow && host_rate > 0) ? 1u : 0u;
  __atomic_store_n(&g_fast_time_mode, mode, __ATOMIC_RELEASE);
}

void quiescent_tick() {
  const auto now = [] {
    uint64_t v;
    asm volatile("mrs %0, cntvct_el0" : "=r"(v));
    return v;
  };
  auto& counter = *reinterpret_cast<std::atomic<uint64_t>*>(g_shared->page + kQuiescentCounter);
  quiescent::Claim step;
  if (quiescent::claim(counter, g_shared->pace, now(), host_rate, &step))
    quiescent::publish(counter, g_shared->pace, step, cntvct);
}

void install() {
  const int fd = static_cast<int>(syscall(SYS_memfd_create, "ikernel-commpage", 1 ));
  void* shared = fd >= 0 && ftruncate(fd, kSharedSize) == 0
                     ? mmap(g_shared, kSharedSize, PROT_READ | PROT_WRITE, MAP_SHARED | (g_shared ? MAP_FIXED : 0), fd, 0)
                     : MAP_FAILED;
  if (shared == MAP_FAILED ||
      mmap(reinterpret_cast<void*>(vm::kCommpage), vm::kPage, PROT_READ, MAP_SHARED | MAP_FIXED, fd, 0) ==
          MAP_FAILED ||
      mmap(reinterpret_cast<void*>(vm::kCommpageRo), vm::kPage, PROT_READ | PROT_WRITE,
           MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED)
    fatal("commpage map failed");
  close(fd);
  for (uint64_t addr : {vm::kCommpage, vm::kCommpageRo}) vm::mark(addr, vm::kPage, true);
  g_shared = static_cast<Shared*>(shared);
  g_shared->pace.store(cntvct() & ~1ull, std::memory_order_relaxed);
  auto* rw = g_shared->page;
  auto* ro = reinterpret_cast<uint8_t*>(vm::kCommpageRo);
  int ncpu = static_cast<int>(sysconf(_SC_NPROCESSORS_CONF));
  uint64_t caps = capabilities(ncpu);
  struct sysinfo si;
  sysinfo(&si);
  uint64_t mem = static_cast<uint64_t>(si.totalram) * si.mem_unit;
  const cpu_topo::Info& topo = cpu_topo::info();

  for (uint8_t* p : {rw, ro}) {
    memcpy(p + 0x000, "commpage 64-bit\0", 16);
    put<uint64_t>(p, 0x010, caps);
    put<uint16_t>(p, 0x01E, 3);
    put<uint32_t>(p, 0x020, static_cast<uint32_t>(caps));
    put<uint8_t>(p, 0x022, static_cast<uint8_t>(ncpu));
    put<uint8_t>(p, 0x024, 14);
    put<uint8_t>(p, 0x025, 14);
    put<uint16_t>(p, 0x026, 64);
    put<uint8_t>(p, 0x02F, cpu_topo::cluster_count(topo));
    put<uint8_t>(p, 0x034, static_cast<uint8_t>(ncpu));
    put<uint8_t>(p, 0x035, static_cast<uint8_t>(ncpu));
    put<uint8_t>(p, 0x036, static_cast<uint8_t>(ncpu));
    put<uint8_t>(p, 0x037, 14);
    put<uint64_t>(p, 0x038, mem);
    put<uint32_t>(p, 0x080, 0xda33d83d);
    put<uint32_t>(p, 0x084, 0);
    cpu_topo::fill_cpu_to_cluster(topo, p + 0x200, 256);
  }


  const bool direct = host_rate == kFrequency;
  put<uint64_t>(rw, 0x088, direct ? kFrequency - boot_counter : 0);
  put<uint8_t>(rw, 0x090, direct ? 1 : 0);
  put<uint8_t>(rw, 0x091, 0);
  put<uint64_t>(rw, 0x098, 0);
  struct timespec now;
  clock_gettime(CLOCK_REALTIME, &now);
  const uint64_t wall_us = static_cast<uint64_t>(now.tv_sec) * 1000000 + now.tv_nsec / 1000;
  put<uint64_t>(rw, 0x0A0, wall_us - absolute_time() / (kFrequency / 1000000));
  put<uint8_t>(rw, 0x0C8, 0);
  mprotect(ro, vm::kPage, PROT_READ);
  update_fast_time(!(log_on(Log::kTrap) || log_on(Log::kEnter) || log_on(Log::kCaller)) &&
                   !probes_configured());
  ILOG(kLoad, "commpage caps %#llx ncpu %d mem %llu timebase %llu/%llu, host counter %llu Hz (CNTFRQ_EL0 %llu)",
       (unsigned long long)caps, ncpu, (unsigned long long)mem,
       (unsigned long long)kTimebaseNumer, (unsigned long long)kTimebaseDenom,
       (unsigned long long)host_rate, (unsigned long long)reported_frequency());
}

}
