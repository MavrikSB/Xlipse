// SPDX-License-Identifier: GPL-3.0-or-later

#include <mach/mach.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

enum { kThreads = 8, kRounds = 30, kPorts = 4000 };

static struct {
  atomic_int started, returned;
} * seen;

static void* waiting(void* arg) {
  (void)arg;
  semaphore_t s;
  if (semaphore_create(mach_task_self(), &s, SYNC_POLICY_FIFO, 0) != KERN_SUCCESS) return NULL;
  atomic_fetch_add(&seen->started, 1);
  mach_timespec_t long_time = {100, 0};
  while (semaphore_timedwait(s, long_time) == KERN_ABORTED) {
  }
  atomic_fetch_add(&seen->returned, 1);
  return NULL;
}

int main(void) {
  int wrong = 0;
  seen = mmap(NULL, sizeof *seen, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0);
  if (seen == MAP_FAILED) return 1;
  for (int round = 0; round < kRounds; ++round) {
    pid_t pid = fork();
    if (pid == 0) {
      semaphore_t more;
      for (int i = 0; i < kPorts; ++i) semaphore_create(mach_task_self(), &more, SYNC_POLICY_FIFO, 0);
      for (int i = 0; i < kThreads; ++i) {
        pthread_t t;
        if (pthread_create(&t, NULL, waiting, NULL) != 0) _exit(8);
      }
      for (int i = 0; i < 2000 && atomic_load(&seen->started) < (round + 1) * kThreads; ++i) usleep(1000);
      usleep(5000);
      _exit(7);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status) != 7) ++wrong;
  }
  const int returned = atomic_load(&seen->returned), started = atomic_load(&seen->started);
  if (started != kRounds * kThreads) ++wrong;
  printf("%s %d of %d waits were begun\n", started == kRounds * kThreads ? "ok" : "FAIL", started, kRounds * kThreads);
  printf("%s %d waits returned in %d processes that were ending\n", returned ? "FAIL" : "ok", returned, kRounds);
  printf("%s %d of them ended in another way than they meant to\n", wrong ? "FAIL" : "ok", wrong);
  if (!returned && !wrong) printf("done\n");
  return returned || wrong;
}
