// SPDX-License-Identifier: GPL-3.0-or-later

#include "abi.h"
#include <errno.h>
#include <stdint.h>

int __mac_syscall(const char* policy, int call, void* arg);

static int query(uint64_t pid, uint64_t* responsible, uint64_t* unique) {
  uint64_t req[5] = {pid, (uint64_t)(uintptr_t)responsible, (uint64_t)(uintptr_t)unique, 0, 0};
  return __mac_syscall("Quarantine", 180, req);
}

int main(void) {
  uint64_t responsible = 0, unique = 0;
  errno = 0;
  int r = query((uint64_t)getpid(), &responsible, &unique);
  int e = errno;
  REC("self", "%d errno %d", r, r ? e : 0);
  REC("self responsible", "%s", responsible > 0 && responsible <= INT32_MAX ? "a process" : "none");
  REC("self unique id", "%s", unique ? "set" : "zero");

  responsible = 0;
  errno = 0;
  r = query(999999, &responsible, &unique);
  e = errno;
  REC("missing pid", "%d errno %d", r, r ? e : 0);

  errno = 0;
  r = __mac_syscall("Quarantine", 180, NULL);
  e = errno;
  REC("no request", "%d errno %d", r, r ? e : 0);
  ABI_END();
  return 0;
}
