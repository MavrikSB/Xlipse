// SPDX-License-Identifier: GPL-3.0-or-later

#include <mach/mach.h>
#include <mach/thread_act.h>
#include <pthread.h>
#include <sched.h>
#include <string.h>

#include "abi.h"

static _Atomic int ready, go;
static thread_act_t g_th;

static void* worker(void* arg) {
  (void)arg;
  g_th = mach_thread_self();
  unsigned v[128];
  for (unsigned n = 0; n < 128; ++n) v[n] = 0x5A0000 + n;
  register const unsigned* p = v;
  unsigned go_flag;
  __asm__ volatile(
      "ld1 {v0.16b - v3.16b}, [%[p]], #64\n\t"
      "ld1 {v4.16b - v7.16b}, [%[p]], #64\n\t"
      "ld1 {v8.16b - v11.16b}, [%[p]], #64\n\t"
      "ld1 {v12.16b - v15.16b}, [%[p]], #64\n\t"
      "ld1 {v16.16b - v19.16b}, [%[p]], #64\n\t"
      "ld1 {v20.16b - v23.16b}, [%[p]], #64\n\t"
      "ld1 {v24.16b - v27.16b}, [%[p]], #64\n\t"
      "ld1 {v28.16b - v31.16b}, [%[p]]\n\t"
      "msr fpsr, %[fpsr]\n\t"
      "msr fpcr, %[fpcr]\n\t"
      "mov x0, #0\n\t"
      "mov x1, #0\n\t"
      "stlr %w[one], [%[ready_p]]\n\t"
      "1: ldar %w[go_flag], [%[go_p]]\n\t"
      "cbz %w[go_flag], 1b\n\t"
      : [p] "+r"(p), [go_flag] "=&r"(go_flag)
      : [one] "r"(1), [fpsr] "r"(0x8000000ul), [fpcr] "r"(1ul << 24),
        [ready_p] "r"(&ready), [go_p] "r"(&go)
      : "memory", "x0", "x1", "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7", "v8", "v9",
        "v10", "v11", "v12", "v13", "v14", "v15", "v16", "v17", "v18", "v19",
        "v20", "v21", "v22", "v23", "v24", "v25", "v26", "v27", "v28", "v29",
        "v30", "v31");
  return 0;
}

static void ask(thread_act_t th, uint32_t flavor, uint32_t want) {
  static uint32_t buf[300];
  memset(buf, 0xBE, sizeof buf);
  uint32_t count = want;
  kern_return_t kr = thread_get_state(th, flavor, (thread_state_t)buf, &count);
  char key[40];
  snprintf(key, sizeof key, "flavor %u in %u words", flavor, want);
  REC(key, "kr=%d count=%u first=%#llx", kr, count, *(unsigned long long*)buf);
}

int main(void) {
  pthread_t t;
  pthread_create(&t, 0, worker, 0);
  while (!ready) sched_yield();
  REC("suspend", "kr=%d", thread_suspend(g_th));

  static uint32_t st6[80];
  uint32_t c6 = 68;
  kern_return_t kr = thread_get_state(g_th, ARM_THREAD_STATE64, (thread_state_t)st6, &c6);
  REC("flavor 6", "kr=%d count=%u", kr, c6);
  if (!kr) {
    REC("flavor 6 head", "%u %u", st6[0], st6[1]);
    REC("flavor 6 pc is set", "%d", st6[64] != 0 || st6[65] != 0);
  }

  static uint32_t st1[80];
  uint32_t c1 = 70;
  kr = thread_get_state(g_th, 1, (thread_state_t)st1, &c1);
  REC("flavor 1", "kr=%d count=%u", kr, c1);
  if (!kr) REC("flavor 1 head", "%u %u", st1[0], st1[1]);

  static uint32_t st17[136];
  memset(st17, 0xBE, sizeof st17);
  uint32_t c17 = 132;
  kr = thread_get_state(g_th, ARM_NEON_STATE64, (thread_state_t)st17, &c17);
  REC("flavor 17", "kr=%d count=%u", kr, c17);
  if (!kr) {
    REC("flavor 17 v0", "%#llx", *(unsigned long long*)&st17[0]);
    REC("flavor 17 v1", "%#llx", *(unsigned long long*)&st17[4]);
    REC("flavor 17 v8", "%#llx", *(unsigned long long*)&st17[32]);
    REC("flavor 17 v31", "%#llx", *(unsigned long long*)&st17[124]);
    REC("flavor 17 fpsr", "%#x", st17[128]);
    REC("flavor 17 fpcr", "%#x", st17[129]);
    REC("flavor 17 tail", "%u %u", st17[130], st17[131]);
  }

  ask(g_th, ARM_NEON_STATE64, 131);
  ask(mach_thread_self(), ARM_NEON_STATE64, 130);
  ask(g_th, ARM_NEON_STATE64, 200);
  ask(g_th, 99, 70);

  thread_resume(g_th);
  go = 1;
  pthread_join(t, 0);
  ABI_END();
  return 0;
}
