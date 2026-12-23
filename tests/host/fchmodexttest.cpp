// SPDX-License-Identifier: GPL-3.0-or-later
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "../../kernel/darwin.h"
#include "../../kernel/proc.h"
#include "../../kernel/shm.h"
#include "../../kernel/trap.h"

namespace idroid {
uint32_t g_log_mask = 0;
char g_exe_path[1024];
void logf(const char* fmt, ...) {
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
using namespace idroid::trap;

static int failures;

static void check(bool ok, const char* what) {
  if (!ok) {
    fprintf(stderr, "FAIL %s\n", what);
    ++failures;
  } else {
    printf("ok %s\n", what);
  }
}


static bool guest_state(int fd, uint32_t* mode, uint32_t* uid, uint32_t* gid) {
  struct stat st;
  if (fstat(fd, &st) != 0) return false;
  darwin::apply_guest_mode(st, nullptr, fd);
  *mode = st.st_mode & 07777;
  *uid = st.st_uid;
  *gid = st.st_gid;
  return true;
}

int main() {
  shm::init();
  proc::init_first(getpid());

  const char* dir = getenv("TMPDIR");
  if (!dir || !*dir) dir = access("/data/local/tmp", W_OK) == 0 ? "/data/local/tmp" : "/tmp";

  char path[512];
  snprintf(path, sizeof path, "%s/fchmodext-XXXXXX", dir);
  int fd = mkstemp(path);
  if (fd < 0) fatal("mkstemp %s: %s", path, strerror(errno));
  int closed = open(path, O_RDONLY);
  if (closed < 0) fatal("open %s: %s", path, strerror(errno));
  close(closed);

  uint32_t mode = 0, uid = 0, gid = 0;
  guest_state(fd, &mode, &uid, &gid);
  const uint32_t owner_uid = uid, owner_gid = gid;

  check(fchmod_extended(fd, 0xffffffffu, 0xffffffffu, 0444) == 0, "a read-only mode is set");
  check(guest_state(fd, &mode, &uid, &gid) && mode == 0444, "the guest sees mode 0444");

  check(fchmod_extended(fd, 501, 0xffffffffu, -1) == 0, "a uid alone is changed");
  check(guest_state(fd, &mode, &uid, &gid) && uid == 501 && gid == owner_gid && mode == 0444,
        "the guest sees the new uid with the gid and the mode kept");

  check(fchmod_extended(fd, 0xffffffffu, 502, -1) == 0, "a gid alone is changed");
  check(guest_state(fd, &mode, &uid, &gid) && uid == 501 && gid == 502 && mode == 0444,
        "the guest sees the new gid with the uid and the mode kept");

  check(fchmod_extended(fd, 0xffffffffu, 0xffffffffu, 0644) == 0, "a group-readable mode is set");
  check(guest_state(fd, &mode, &uid, &gid) && mode == 0644 && uid == 501 && gid == 502,
        "the guest sees mode 0644 with the owner kept");

  check(fchmod_extended(fd, 0xffffffffu, 0xffffffffu, -1) == 0, "nothing to change succeeds");
  check(guest_state(fd, &mode, &uid, &gid) && mode == 0644 && uid == 501 && gid == 502,
        "an all-(-1) call leaves the file as it was");

  check(fchmod_extended(fd, 601, 602, 0600) == 0, "a new owner and mode together");
  check(guest_state(fd, &mode, &uid, &gid) && mode == 0600 && uid == 601 && gid == 602,
        "the guest sees both of them");

  check(fchmod_extended(-1, 0xffffffffu, 0xffffffffu, 0644) == EBADF, "a bad descriptor is EBADF");
  check(fchmod_extended(closed, 501, 502, 0644) == EBADF, "a closed descriptor is EBADF");


  char other[512];
  snprintf(other, sizeof other, "%s/fchmodext-XXXXXX", dir);
  int other_fd = mkstemp(other);
  if (other_fd < 0) fatal("mkstemp %s: %s", other, strerror(errno));
  check(fchmod_extended(other_fd, 4321, 502, -1) == 0, "root hands the second file to uid 4321");
  check(guest_state(other_fd, &mode, &uid, &gid) && uid == 4321 && gid == 502,
        "the guest sees the second file under uid 4321 with gid 502");



  check(proc::assume_identity(4321, 4321) == 0, "the caller assumes an ordinary identity");
  check(fchmod_extended(fd, 0xffffffffu, 0xffffffffu, -1) == 0,
        "an all-(-1) call is allowed for anyone with the descriptor");
  check(fchmod_extended(fd, 501, 502, 0600) == EPERM, "moving the owner to a third party is EPERM");
  check(fchmod_extended(fd, 4321, 0xffffffffu, -1) == EPERM,
        "taking over another user's file is EPERM");
  check(fchmod_extended(fd, 0xffffffffu, 4321, -1) == EPERM,
        "changing another user's file's group is EPERM");
  check(guest_state(fd, &mode, &uid, &gid) && uid == 601 && gid == 602 && mode == 0600,
        "a refused change leaves the owner, the group and the mode as they were");
  check(fchmod_extended(other_fd, 0xffffffffu, 4321, -1) == 0, "an owner may set its own group");
  check(guest_state(other_fd, &mode, &uid, &gid) && uid == 4321 && gid == 4321,
        "the guest sees the second file under uid 4321 with gid 4321");

  check(proc::assume_identity(proc::kAuthIdNone, proc::kAuthIdNone) == 0, "the caller returns to root");
  check(fchmod_extended(fd, 501, 502, 0600) == 0, "root may move the owner again");


  check(fchmod_extended(fd, owner_uid, owner_gid, 0600) == 0, "the owner returns to the caller's");

  close(other_fd);
  unlink(other);
  close(fd);
  unlink(path);
  if (failures) {
    printf("%d checks failed\n", failures);
    return 1;
  }
  printf("done\n");
  return 0;
}
