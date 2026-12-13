// SPDX-License-Identifier: GPL-3.0-or-later

#include <errno.h>
#include <stdint.h>
#include <string.h>

#include "abi.h"

extern int proc_pidinfo(int pid, int flavor, uint64_t arg, void* buffer, int buffersize);

enum { TASKALLINFO = 2, TBSDINFO = 3, TASKINFO = 4, BSDINFO_SIZE = 136, FLAG_LP64 = 0x10 };

static uint32_t u32(const uint8_t* b, int off) {
  uint32_t v;
  memcpy(&v, b + off, 4);
  return v;
}

static uint64_t u64(const uint8_t* b, int off) {
  uint64_t v;
  memcpy(&v, b + off, 8);
  return v;
}

int main(void) {
  pid_t self = getpid();
  uint8_t bsd[512], task[512], all[512];
  memset(bsd, 0, sizeof bsd);
  memset(task, 0, sizeof task);
  memset(all, 0, sizeof all);

  errno = 0;
  int nbsd = proc_pidinfo(self, TBSDINFO, 0, bsd, sizeof bsd);
  REC("bsdinfo", "r=%d errno=%d", nbsd, nbsd > 0 ? 0 : errno);
  errno = 0;
  int ntask = proc_pidinfo(self, TASKINFO, 0, task, sizeof task);
  REC("taskinfo", "r=%d errno=%d", ntask, ntask > 0 ? 0 : errno);
  errno = 0;
  int nall = proc_pidinfo(self, TASKALLINFO, 0, all, sizeof all);
  REC("taskallinfo", "r=%d errno=%d", nall, nall > 0 ? 0 : errno);
  REC("taskallinfo is bsdinfo then taskinfo", "%d", nall == nbsd + ntask && nbsd == BSDINFO_SIZE);

  REC("taskallinfo names this process", "%d", u32(all, 12) == (uint32_t)self);
  REC("taskallinfo names its parent", "%d", u32(all, 16) == (uint32_t)getppid());
  REC("taskallinfo uid and gid", "%d",
      u32(all, 20) == geteuid() && u32(all, 24) == getegid() && u32(all, 28) == getuid());
  REC("taskallinfo name as bsdinfo's", "%d", strncmp((char*)all + 48, (char*)bsd + 48, 16) == 0);
  REC("taskallinfo 64-bit", "%d", (u32(all, 0) & FLAG_LP64) != 0);
  REC("taskallinfo status as bsdinfo's", "%d", u32(all, 4) == u32(bsd, 4));
  REC("taskallinfo has a virtual size", "%d", u64(all, BSDINFO_SIZE) > 0);
  REC("taskallinfo has a resident size", "%d", u64(all, BSDINFO_SIZE + 8) > 0);

  if (nall > 0) {
    errno = 0;
    int r = proc_pidinfo(self, TASKALLINFO, 0, all, nall - 1);
    REC("taskallinfo, a byte short", "r=%d errno=%d", r, r > 0 ? 0 : errno);
  }

  ABI_END();
  return 0;
}
