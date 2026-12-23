// SPDX-License-Identifier: GPL-3.0-or-later
#include <errno.h>
#include <fcntl.h>
#include <sys/event.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <time.h>

#include "abi.h"

#define PAIRS 200

static int pairs[PAIRS][2];
static const struct timespec now = {0, 0};
static const struct timespec patience = {5, 0};

static void watch(int q, int fd, short filter, unsigned short flags, long udata) {
  struct kevent ev;
  EV_SET(&ev, fd, filter, EV_ADD | flags, 0, 0, (void*)udata);
  kevent(q, &ev, 1, NULL, 0, &now);
}


static int observe(int observer, int n) {
  int seen = 0;
  struct kevent out[16];
  while (seen < n) {
    int got = kevent(observer, NULL, 0, out, 16, &patience);
    if (got <= 0) break;
    seen += got;
  }
  return seen;
}

static void drain(int fd) {
  char buf[4096];
  while (recv(fd, buf, sizeof buf, MSG_DONTWAIT) > 0) {}
}



static void fill(int fd) {
  static const char buf[4096];
  while (send(fd, buf, sizeof buf, 0) > 0) {}
  while (send(fd, buf, 1, 0) > 0) {}
}



static int setup(const char* key, int sv[2], int* q, int* observer) {
  if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) {
    REC(key, "socketpair errno %d", errno);
    return 0;
  }
  *q = kqueue();
  *observer = kqueue();
  if (*q < 0 || *observer < 0) {
    REC(key, "kqueue errno %d", errno);
    return 0;
  }
  return 1;
}

static void teardown(int sv[2], int q, int observer) {
  if (observer >= 0) close(observer);
  if (q >= 0) close(q);
  if (sv[0] >= 0) close(sv[0]);
  if (sv[1] >= 0) close(sv[1]);
}


static void single(const char* key, unsigned short flags) {
  int sv[2] = {-1, -1}, q = -1, observer = -1;
  if (!setup(key, sv, &q, &observer)) return teardown(sv, q, observer);
  watch(q, sv[0], EVFILT_READ, flags, 0);

  if (flags & EV_CLEAR) watch(observer, q, EVFILT_READ, EV_ONESHOT, 0);
  else watch(observer, sv[0], EVFILT_READ, EV_ONESHOT, 0);
  write(sv[1], "x", 1);
  int seen = observe(observer, 1);
  drain(sv[0]);
  struct kevent ev;
  int drained = kevent(q, NULL, 0, &ev, 1, &now);
  write(sv[1], "yz", 2);
  int again = kevent(q, NULL, 0, &ev, 1, &patience);
  REC(key, "seen %d events %d then %d data %ld", seen, drained, again,
      again == 1 ? (long)ev.data : -1L);
  teardown(sv, q, observer);
}



static void writable(const char* key) {
  int sv[2] = {-1, -1}, q = -1, observer = -1;
  if (!setup(key, sv, &q, &observer)) return teardown(sv, q, observer);
  if (fcntl(sv[0], F_SETFL, O_NONBLOCK) != 0) {
    REC(key, "fcntl errno %d", errno);
    return teardown(sv, q, observer);
  }
  fill(sv[0]);
  watch(q, sv[0], EVFILT_WRITE, 0, 0);
  struct kevent ev;
  int full = kevent(q, NULL, 0, &ev, 1, &now);
  watch(observer, q, EVFILT_READ, EV_ONESHOT, 0);
  drain(sv[1]);
  int seen = observe(observer, 1);
  fill(sv[0]);
  int refilled = kevent(q, NULL, 0, &ev, 1, &now);
  drain(sv[1]);
  int again = kevent(q, NULL, 0, &ev, 1, &patience);
  REC(key, "full %d seen %d events %d then %d filter %d", full, seen, refilled, again,
      again == 1 ? ev.filter : 0);
  teardown(sv, q, observer);
}





static void many(const char* key, int keep) {
  int q = kqueue(), observer = kqueue();
  if (q < 0 || observer < 0) {
    REC(key, "kqueue errno %d", errno);
    if (q >= 0) close(q);
    if (observer >= 0) close(observer);
    return;
  }
  for (int i = 0; i < PAIRS; ++i) {
    watch(q, pairs[i][0], EVFILT_READ, 0, i);
    watch(observer, pairs[i][0], EVFILT_READ, EV_ONESHOT, i);
    write(pairs[i][1], "x", 1);
  }
  int seen = observe(observer, PAIRS);
  for (int i = 0; i < PAIRS; ++i)
    if (i != keep) drain(pairs[i][0]);
  struct kevent out[8];
  int n = kevent(q, NULL, 0, out, 8, &now);
  REC(key, "seen %d events %d pair %ld", seen, n, n == 1 ? (long)out[0].udata : -1L);
  drain(pairs[keep][0]);
  close(observer);
  close(q);
}

int main(void) {
  struct rlimit rl;
  if (getrlimit(RLIMIT_NOFILE, &rl) != 0) {
    REC("nofile", "getrlimit errno %d", errno);
  } else if (rl.rlim_cur < 4 * PAIRS) {
    rl.rlim_cur = 4 * PAIRS;
    if (setrlimit(RLIMIT_NOFILE, &rl) != 0) REC("nofile", "setrlimit errno %d", errno);
  }
  single("drained then written", 0);
  single("clear drained then written", EV_CLEAR);
  writable("write refilled then drained");
  int made = 0;
  for (int i = 0; i < PAIRS; ++i) made += socketpair(AF_UNIX, SOCK_STREAM, 0, pairs[i]) == 0;
  if (made == PAIRS) {
    many("kept added first", 0);
    many("kept added last", PAIRS - 1);
  } else {
    REC("pairs", "made %d of %d errno %d", made, PAIRS, errno);
  }
  ABI_END();
  return 0;
}
