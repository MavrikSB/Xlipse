// SPDX-License-Identifier: GPL-3.0-or-later

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#include "../../kernel/darwin.h"
#include "../../kernel/path.h"

namespace idroid {
uint32_t g_log_mask = 0;
void logf(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc(10, stderr);
}
[[noreturn]] void fatal(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  abort();
}
}

using namespace idroid;

static int failures;

static void same(const char* what, long long got, long long want) {
  if (got != want) {
    fprintf(stderr, "FAIL %s: %lld, want %lld\n", what, got, want);
    ++failures;
  } else {
    printf("ok %s: %lld\n", what, got);
  }
}

static long long darwin_dev(dev_t linux_dev) {
  return static_cast<long long>((major(linux_dev) << 24) | minor(linux_dev));
}

int main() {
  darwin::stat64_ out{};
  struct stat st{};

  st.st_rdev = makedev(1, 3);
  darwin::stat_from_linux(st, &out);
  same("st_rdev 1:3", out.rdev, 0x01000003);

  st.st_rdev = makedev(5, 0x12345);
  darwin::stat_from_linux(st, &out);
  same("st_rdev 5:0x12345", out.rdev, 0x05012345);

  if (stat("/dev/null", &st) == 0) {
    darwin::stat_from_linux(st, &out);
    same("/dev/null st_rdev", out.rdev, darwin_dev(st.st_rdev));
  } else {
    perror("stat /dev/null");
    ++failures;
  }

  const char* tmp = getenv("TMPDIR");
  if (!tmp || !*tmp) tmp = access("/data/local/tmp", W_OK) == 0 ? "/data/local/tmp" : "/tmp";
  char p[256];
  snprintf(p, sizeof p, "%s/stattest.XXXXXX", tmp);
  int fd = mkstemp(p);
  if (fd < 0) {
    perror("mkstemp");
    return 2;
  }
  if (fstat(fd, &st) != 0) {
    perror("fstat");
    return 2;
  }
  darwin::stat_from_linux(st, &out);
  same("a file's st_rdev", out.rdev, 0);
  close(fd);
  unlink(p);

  darwin::g_macos_ssv = true;
  {
    struct stat shared_st{};
    shared_st.st_mode = S_IFDIR | 0755;
    darwin::apply_guest_mode(shared_st, "/Users/Shared", -1, true, true, false);
    same("/Users/Shared uid", shared_st.st_uid, 0);

    struct stat shared_file{};
    shared_file.st_mode = S_IFREG | 0644;
    darwin::apply_guest_mode(shared_file, "/Users/Shared/item", -1, true, true, false);
    same("/Users/Shared/item uid", shared_file.st_uid, 0);

    struct stat shared_user{};
    shared_user.st_mode = S_IFREG | 0644;
    darwin::apply_guest_mode(shared_user, "/Users/SharedUser/item", -1, true, true, false);
    same("/Users/SharedUser/item uid", shared_user.st_uid, 501);
  }
  darwin::g_macos_ssv = false;

  if (failures) {
    fprintf(stderr, "%d failures\n", failures);
    return 1;
  }
  printf("done\n");
  return 0;
}
