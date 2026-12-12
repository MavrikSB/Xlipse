// SPDX-License-Identifier: GPL-3.0-or-later

#include <mach/mach.h>
#include <mach/vm_map.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

static uint8_t* grow(uint8_t* old, size_t size) {
  uint8_t* fresh = mmap(0, size * 4, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
  if (fresh == MAP_FAILED) return NULL;
  vm_address_t at = (vm_address_t)fresh;
  vm_prot_t cur = 0, max = 0;
  kern_return_t kr = vm_remap(mach_task_self(), &at, size, 0, VM_FLAGS_OVERWRITE, mach_task_self(),
                              (vm_address_t)old, FALSE, &cur, &max, VM_INHERIT_COPY);
  if (kr != KERN_SUCCESS || at != (vm_address_t)fresh) {
    printf("vm_remap: kr %d at %#lx (asked %p)\n", kr, (unsigned long)at, fresh);
    return NULL;
  }
  return fresh;
}

enum { kWords = 64 * 1024 / 8 };
static _Atomic int g_stop;
static uint64_t g_passes;

static void* counter(void* arg) {
  volatile uint64_t* words = arg;
  while (!atomic_load(&g_stop)) {
    for (int i = 0; i < kWords; ++i) words[i]++;
    g_passes++;
  }
  return NULL;
}

int main(void) {
  int bad = 0;
  const size_t k = 256 * 1024;
  uint8_t* a = mmap(0, k, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
  for (size_t i = 0; i < k; ++i) a[i] = (uint8_t)(i * 7 + 1);

  uint8_t* b = grow(a, k);
  if (!b) { printf("FAILED\n"); return 0; }
  bad |= memcmp(a, b, k) != 0;
  a[5] = 0xA5;
  bad |= b[5] != 0xA5;
  b[70000] = 0x5A;
  bad |= a[70000] != 0x5A;
  bad |= b[k] != 0 || b[4 * k - 1] != 0;
  b[k + 3] = 9;

  uint8_t* c = grow(b, 4 * k);
  if (!c) { printf("FAILED\n"); return 0; }
  bad |= memcmp(b, c, 4 * k) != 0 || c[5] != 0xA5 || c[k + 3] != 9;
  a[9] = 0x77;
  bad |= b[9] != 0x77 || c[9] != 0x77;
  c[k + 100] = 0x33;
  bad |= b[k + 100] != 0x33;
  c[11] = 0x44;
  bad |= a[11] != 0x44;
  if (bad) printf("the regions differ\n");

  uint8_t* code = mmap(NULL, k, PROT_READ | PROT_WRITE | PROT_EXEC,
                       MAP_PRIVATE | MAP_ANON | MAP_JIT, -1, 0);
  if (code == MAP_FAILED) { printf("FAILED\n"); return 0; }
  if (mprotect(code, k, PROT_READ | PROT_EXEC) != 0) { printf("FAILED\n"); return 0; }
  uint8_t* alias = grow(code, k);
  if (!alias || mprotect(alias, k, PROT_READ | PROT_WRITE) != 0) { printf("FAILED\n"); return 0; }
  alias[7] = 0x5A;
  bad |= code[7] != 0x5A;

  uint64_t* old = mmap(0, kWords * 8, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
  pthread_t t;
  pthread_create(&t, NULL, counter, old);
  uint64_t* grown = NULL;
  for (int round = 0; round < 20 && !bad; ++round) {
    uint64_t* fresh = (uint64_t*)grow((uint8_t*)(grown ? grown : old), kWords * 8);
    if (!fresh) { bad = 1; break; }
    grown = fresh;
  }
  atomic_store(&g_stop, 1);
  pthread_join(t, NULL);
  if (grown) {
    for (int i = 0; i < kWords; ++i) {
      if (old[i] != g_passes || grown[i] != g_passes) {
        printf("word %d: %llu in the old region, %llu in the grown one, %llu passes\n", i,
               (unsigned long long)old[i], (unsigned long long)grown[i], (unsigned long long)g_passes);
        bad = 1;
        break;
      }
    }
  }

  printf(bad ? "FAILED\n" : "done\n");
  return 0;
}
