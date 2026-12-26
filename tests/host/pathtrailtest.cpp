// SPDX-License-Identifier: GPL-3.0-or-later
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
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


static void expect(const char* path, int want, const char* host_want = nullptr,
                   bool follow = true) {
  char host[path::kMax];
  int e = path::resolve(path, follow, host);
  if (e != want) {
    fprintf(stderr, "FAIL %s: errno %d, want %d\n", path, e, want);
    ++failures;
  } else if (want == 0 && host_want && strcmp(host, host_want) != 0) {
    fprintf(stderr, "FAIL %s: host %s, want %s\n", path, host, host_want);
    ++failures;
  } else {
    printf("ok %s\n", path);
  }
}

int main() {
  char root[path::kMax], p[path::kMax], dir[path::kMax], file[path::kMax], link[path::kMax];
  snprintf(root, sizeof root, "/tmp/pathtrailtest.XXXXXX");
  if (!mkdtemp(root)) {
    perror("mkdtemp");
    return 2;
  }
  auto at = [&](const char* rel, char* out) { snprintf(out, path::kMax, "%s%s", root, rel); };
  at("/dir", p); mkdir(p, 0755);
  at("/dir/sub", p); mkdir(p, 0755);
  at("/dir/file", p); if (FILE* f = fopen(p, "w")) fclose(f);
  at("/linkdir", p); symlink("dir", p);
  at("/linkfile", p); symlink("dir/file", p);
  at("/dangling", p); symlink("nowhere", p);
  path::set_root(root);
  at("/dir", dir);
  at("/dir/file", file);
  at("/linkdir", link);


  expect("/dir/", 0, dir);
  expect("/dir/", 0, dir, false);
  expect("/dir//", 0, dir);
  expect("/dir/./", 0, dir);
  expect("/dir/sub/../", 0, dir);
  expect("/", 0);

  expect("/dir/file/", darwin::ENOTDIR_);
  expect("/dir/file/", darwin::ENOTDIR_, nullptr, false);
  expect("/dir/file/.", darwin::ENOTDIR_);
  expect("/missing/", darwin::ENOENT_);

  expect("/linkdir/", 0, dir);
  expect("/linkdir/", 0, dir, false);
  expect("/linkfile/", darwin::ENOTDIR_);
  expect("/dangling/", darwin::ENOENT_);

  expect("/linkdir", 0, link, false);

  expect("/.nofollow/linkdir/", darwin::ELOOP_);
  expect("/.nofollow/dir/", 0, dir);

  char named[path::kMax];
  at("/.nofollow", named);
  expect("/.nofollow", 0, named);

  at("/dir/sub", p); rmdir(p);
  at("/dir/file", p); unlink(p);
  at("/linkdir", p); unlink(p);
  at("/linkfile", p); unlink(p);
  at("/dangling", p); unlink(p);
  at("/dir", p); rmdir(p);
  rmdir(root);

  if (failures) {
    fprintf(stderr, "%d failures\n", failures);
    return 1;
  }
  printf("pathtrailtest: all ok\n");
  return 0;
}
