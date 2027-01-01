// SPDX-License-Identifier: GPL-3.0-or-later

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "../../kernel/darwin.h"
#include "../../kernel/log.h"
#include "../../kernel/trap.h"
#include "../../kernel/gen/trap_names.inc"

namespace idroid {
char g_exe_path[1024];
bool g_carplay = false;
}

namespace idroid::trap {
bool fs_call(Ctx& c, int n, const uint64_t* a, Sys* out);
}

using namespace idroid;
using namespace idroid::trap;
namespace d = idroid::darwin;

static int failures;
static int g_report = 2;
static void check(bool ok, const char* what) {
  if (!ok) { dprintf(g_report, "FAIL %s\n", what); ++failures; }
  else { printf("ok %s\n", what); }
}

static char g_written[8192];
static void take_written(const char* log_path) {
  g_written[0] = 0;
  const int fd = open(log_path, O_RDWR);
  if (fd < 0) return;
  const ssize_t n = read(fd, g_written, sizeof g_written - 1);
  if (n > 0) g_written[n] = 0;
  if (ftruncate(fd, 0) != 0) dprintf(g_report, "could not empty %s\n", log_path);
  close(fd);
}
static bool named(const char* s) { return strstr(g_written, s) != nullptr; }

static int make_temp(char* out, size_t len, const char* name) {
  const char* dirs[3] = {getenv("TMPDIR"), "/tmp", "/data/local/tmp"};
  for (const char* dir : dirs) {
    if (!dir || !*dir) continue;
    snprintf(out, len, "%s/%s.XXXXXX", dir, name);
    const int fd = mkstemp(out);
    if (fd >= 0) return fd;
  }
  out[0] = 0;
  return -1;
}

int main() {
  g_report = dup(2);
  char log_path[512];
  const int log_fd = make_temp(log_path, sizeof log_path, "bsdflocklogtest-log");
  if (log_fd < 0) { perror("mkstemp"); return 1; }
  if (dup2(log_fd, 2) < 0) { perror("dup2"); return 1; }
  close(log_fd);
  log_init();

  char path[512];
  const int holder = make_temp(path, sizeof path, "bsdflocklogtest");
  if (holder < 0) { perror("mkstemp"); return 1; }
  check(flock(holder, LOCK_EX) == 0, "the first descriptor holds the exclusive lock");

  const int second = open(path, O_RDWR);
  check(second >= 0, "a second descriptor opens the same file");

  Ctx c{nullptr, nullptr};
  Sys out;
  uint64_t a[2] = {static_cast<uint64_t>(second), LOCK_EX | LOCK_NB};
  check(fs_call(c, gen::B_flock, a, &out), "flock reaches the kernel's handler");
  check(out.err == d::EAGAIN_, "the guest is told EAGAIN (35), not the host's number");
  take_written(log_path);
  check(g_written[0] != 0, "a failed lock writes one line");
  check(named("ikernel: lock: flock failed on"), "the line names the call and the failure");
  check(named("errno 35: EAGAIN"), "the line names the guest's errno 35 as EAGAIN");
  check(!named("EDEADLK"), "the line does not report a deadlock for lock contention");
  check(named(path), "the line names the file the lock failed on");

  uint64_t unlock[2] = {static_cast<uint64_t>(holder), LOCK_UN};
  check(fs_call(c, gen::B_flock, unlock, &out) && out.err == 0, "unlocking succeeds");
  take_written(log_path);
  check(g_written[0] == 0, "a lock that succeeds writes no line");

  uint64_t shared[2] = {static_cast<uint64_t>(second), LOCK_SH | LOCK_NB};
  check(fs_call(c, gen::B_flock, shared, &out) && out.err == 0, "the shared lock is taken once the exclusive one is gone");
  take_written(log_path);
  check(g_written[0] == 0, "a successful shared lock writes no line");

  close(second);
  close(holder);
  unlink(path);
  unlink(log_path);
  if (failures) { dprintf(g_report, "%d bsdflocklogtest checks failed\n", failures); return 1; }
  printf("all bsdflocklogtest checks passed\n");
  return 0;
}
