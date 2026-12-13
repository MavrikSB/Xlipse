// SPDX-License-Identifier: GPL-3.0-or-later

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "abi.h"

extern int __pthread_chdir(const char* path);
extern int __pthread_fchdir(int fd);

static char base[256], dir_a[300], dir_b[300], file_in_a[320];

static const char* where(void) {
  struct stat st;
  int a = stat("only-in-a", &st) == 0, b = stat("only-in-b", &st) == 0;
  return a && !b ? "a" : b && !a ? "b" : !a && !b ? "neither" : "both";
}

static void touch(const char* dir, const char* name) {
  char p[400];
  snprintf(p, sizeof p, "%s/%s", dir, name);
  close(open(p, O_CREAT | O_WRONLY, 0644));
}

static char other_saw[16];
static void* other_thread(void* arg) {
  (void)arg;
  strcpy(other_saw, where());
  return NULL;
}

static void* worker(void* arg) {
  (void)arg;
  int r = __pthread_chdir(dir_a);
  REC("pthread_chdir", "r=%d errno=%d", r, r ? errno : 0);
  REC("thread after pthread_chdir", "%s", where());

  pthread_t t;
  pthread_create(&t, NULL, other_thread, NULL);
  pthread_join(t, NULL);
  REC("another thread meanwhile", "%s", other_saw);

  fflush(stdout);
  pid_t pid = fork();
  if (pid == 0) {
    pthread_t c;
    pthread_create(&c, NULL, other_thread, NULL);
    pthread_join(c, NULL);
    _exit(strcmp(other_saw, "a") == 0 ? 10 : strcmp(other_saw, "b") == 0 ? 11 : 12);
  }
  int st = 0;
  waitpid(pid, &st, 0);
  REC("child forked from it, another thread", "%s",
      WIFEXITED(st) && WEXITSTATUS(st) == 10 ? "a" : WIFEXITED(st) && WEXITSTATUS(st) == 11 ? "b" : "neither");

  r = chdir(dir_b);
  REC("process chdir", "r=%d errno=%d", r, r ? errno : 0);
  REC("thread after process chdir", "%s", where());

  r = __pthread_fchdir(-1);
  REC("pthread_fchdir -1", "r=%d errno=%d", r, r ? errno : 0);
  REC("thread after pthread_fchdir -1", "%s", where());

  int fd = open(dir_a, O_RDONLY | O_DIRECTORY);
  r = __pthread_fchdir(fd);
  REC("pthread_fchdir", "r=%d errno=%d", r, r ? errno : 0);
  REC("thread after pthread_fchdir", "%s", where());
  close(fd);

  r = __pthread_chdir(file_in_a);
  REC("pthread_chdir to a file", "r=%d errno=%d", r, r ? errno : 0);
  char missing[400];
  snprintf(missing, sizeof missing, "%s/missing", base);
  r = __pthread_chdir(missing);
  REC("pthread_chdir to nothing", "r=%d errno=%d", r, r ? errno : 0);
  r = __pthread_fchdir(9999);
  REC("pthread_fchdir bad fd", "r=%d errno=%d", r, r ? errno : 0);
  fd = open(file_in_a, O_RDONLY);
  r = __pthread_fchdir(fd);
  REC("pthread_fchdir to a file", "r=%d errno=%d", r, r ? errno : 0);
  close(fd);
  REC("thread after the failures", "%s", where());
  return NULL;
}

int main(void) {
  snprintf(base, sizeof base, "%s/abi-pthread-chdir-XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
  if (!mkdtemp(base)) { REC("mkdtemp", "errno=%d", errno); ABI_END(); return 0; }
  snprintf(dir_a, sizeof dir_a, "%s/a", base);
  snprintf(dir_b, sizeof dir_b, "%s/b", base);
  mkdir(dir_a, 0755);
  mkdir(dir_b, 0755);
  touch(dir_a, "only-in-a");
  touch(dir_b, "only-in-b");
  snprintf(file_in_a, sizeof file_in_a, "%s/only-in-a", dir_a);

  chdir(base);
  REC("main thread at the start", "%s", where());
  pthread_t t;
  pthread_create(&t, NULL, worker, NULL);
  pthread_join(t, NULL);
  REC("main thread at the end", "%s", where());

  unlink(file_in_a);
  char p[400];
  snprintf(p, sizeof p, "%s/only-in-b", dir_b);
  unlink(p);
  rmdir(dir_a);
  rmdir(dir_b);
  chdir("/");
  rmdir(base);
  ABI_END();
  return 0;
}
