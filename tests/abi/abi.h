// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <signal.h>
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>

#define REC(key, fmt, ...) (printf("@ %s: " fmt "\n", key, ##__VA_ARGS__), fflush(stdout))

#define ABI_END() REC("end", "reached")

static inline void abi_child(const char* key, void (*fn)(void)) {
  fflush(stdout);
  pid_t pid = fork();
  if (pid == 0) {
    fn();
    fflush(stdout);
    _exit(0);
  }
  int st = 0;
  if (pid < 0 || waitpid(pid, &st, 0) != pid) REC(key, "no child");
  else if (WIFSIGNALED(st)) REC(key, "signal %d", WTERMSIG(st));
  else REC(key, "exit %d", WEXITSTATUS(st));
}
