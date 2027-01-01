// SPDX-License-Identifier: GPL-3.0-or-later

#include "../../guest/installer/pkg_spawn.h"

#include <cstdio>
#include <cstring>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

int failures = 0;

void check(bool ok, const char* what) {
  if (!ok) {
    fprintf(stderr, "FAIL %s\n", what);
    ++failures;
  } else {
    printf("ok %s\n", what);
  }
}

}

int main(int argc, char** argv) {
  if (argc == 2 && !strcmp(argv[1], "mask")) {
    sigset_t mask;
    sigemptyset(&mask);
    sigprocmask(SIG_BLOCK, nullptr, &mask);
    return sigismember(&mask, SIGCHLD) || sigismember(&mask, SIGTERM) || getpgrp() != getpid();
  }
  sigset_t block;
  sigemptyset(&block);
  sigaddset(&block, SIGCHLD);
  sigaddset(&block, SIGTERM);
  sigprocmask(SIG_BLOCK, &block, nullptr);
  char self[] = "/proc/self/exe", mode[] = "mask";
  char* args[] = {self, mode, nullptr};
  char* env[] = {nullptr};
  pid_t child = -1;
  int status = -1;
  check(pkgSpawn(&child, self, nullptr, POSIX_SPAWN_SETPGROUP, args, env) == 0 &&
            waitpid(child, &status, 0) == child && status == 0,
        "a spawned program starts with no signal blocked, and with the caller's flags");

  if (failures) {
    fprintf(stderr, "pkgspawntest: %d failed\n", failures);
    return 1;
  }
  printf("pkgspawntest: all ok\n");
  return 0;
}
