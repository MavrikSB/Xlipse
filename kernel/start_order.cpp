// SPDX-License-Identifier: GPL-3.0-or-later

#include "start_order.h"

#include "log.h"
#include "signals.h"
#include "threads.h"

namespace idroid::start_order {
namespace {

std::atomic<Part> g_part{Part::kUsual};
std::atomic<pid_t> g_waiter{0};
cpu_set_t g_few;
std::atomic<bool> g_confined{false};

std::atomic<bool> g_ending{false};

struct Ending {
  Ending() {
    while (g_ending.exchange(true, std::memory_order_acquire)) {
      const struct timespec ts = {0, 100000};
      nanosleep(&ts, nullptr);
    }
  }
  ~Ending() { g_ending.store(false, std::memory_order_release); }
};

void end_part(bool last) {
  Ending hold;
  const Part was = g_part.exchange(Part::kUsual, std::memory_order_acq_rel);
  if (was == Part::kFirst || was == Part::kLast) threads::qos_nice_apply_again();
  if (g_confined.load(std::memory_order_acquire)) move_all(cpu_topo::info().e_mask, cpu_topo::info().all_mask);
  if (last) g_confined.store(false, std::memory_order_release);
}

void wait_ms(int64_t ms) {
  const struct timespec ts = {ms / 1000, ms % 1000 * 1000000};
  nanosleep(&ts, nullptr);
}

void ease() {
  Ending hold;
  Part later = Part::kLater;
  if (!g_part.compare_exchange_strong(later, Part::kLast, std::memory_order_acq_rel)) return;
  threads::qos_nice_apply_again();
  move_all(g_few, cpu_topo::info().e_mask);
}

int64_t cpu_ms() {
  struct timespec ts {};
  clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
  return int64_t{ts.tv_sec} * 1000 + ts.tv_nsec / 1000000;
}

void wait_until_quiet() {
  int64_t cpu = cpu_ms(), at = coarse_ms();
  while (goes_last() && at - began->load(std::memory_order_relaxed) < kLongestMs) {
    wait_ms(kLookMs);
    const int64_t cpu_now = cpu_ms(), now = coarse_ms();
    if (quiet(cpu_now - cpu, now - at)) return;
    cpu = cpu_now;
    at = now;
  }
}

void* end_main(void*) {
  pthread_setname_np(pthread_self(), "start-order");
  {
    Ending hold;
    if (g_confined.load(std::memory_order_acquire)) release_thread(cpu_topo::info(), cpu_topo::info().e_mask, 0);
  }
  while (const int64_t left = left_ms()) wait_ms(left);
  ease();
  wait_until_quiet();
  g_waiter.store(0, std::memory_order_release);
  end_part(false);
  if (g_confined.load(std::memory_order_acquire)) {
    sleep(1);
    end_part(true);
  }
  return nullptr;
}

bool start_waiter() {
  const pid_t me = getpid();
  if (g_waiter.exchange(me, std::memory_order_acq_rel) == me) return true;
  pthread_t th;
  if (create_host_thread(&th, nullptr, end_main, nullptr)) {
    g_waiter.store(0, std::memory_order_release);
    return false;
  }
  pthread_detach(th);
  return true;
}

}

bool goes_first() { return g_part.load(std::memory_order_acquire) == Part::kFirst; }
bool goes_last() { return g_part.load(std::memory_order_acquire) == Part::kLast; }

void end() { end_part(true); }

void after_fork() {
  g_part.store(Part::kUsual, std::memory_order_release);
  g_ending.store(false, std::memory_order_release);
  if (g_confined.exchange(false, std::memory_order_acq_rel)) release_thread(cpu_topo::info(), cpu_topo::info().e_mask, 0);
}

void begin(const char* path) {
  const Part part = part_of(path);
  const int64_t length = part == Part::kLater ? kLateMs : kStartMs;
  if (part == Part::kUsual || !left_ms(length)) return;
  if (part == Part::kLater) {
    Ending hold;
    if (!confine(cpu_topo::info(), &g_few)) return;
    g_confined.store(true, std::memory_order_release);
  }
  g_part.store(part, std::memory_order_release);
  if (part == Part::kFirst) threads::qos_nice_apply_again();
  if (!start_waiter() || !left_ms(length)) end();
}

}
