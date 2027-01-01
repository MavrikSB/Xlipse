// SPDX-License-Identifier: GPL-3.0-or-later

#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "../kernel/display_link.h"

enum { kMaxFds = 64 };

static ssize_t retry_release(int from, int to, char* data, ssize_t size, struct msghdr* msg) {
  if (errno != ETOOMANYREFS || size != sizeof(struct DisplayPacket)) return -1;
  struct DisplayPacket packet;
  memcpy(&packet, data, sizeof packet);
  if (packet.magic != kDisplayReleased || packet.b != kDisplayReleaseFence) return -1;
  struct cmsghdr* c = CMSG_FIRSTHDR(msg);
  if (!c || c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS ||
      c->cmsg_len != CMSG_LEN(sizeof(int)) || CMSG_NXTHDR(msg, c))
    return -1;
  int fence;
  memcpy(&fence, CMSG_DATA(c), sizeof fence);
  struct pollfd wait[] = {{fence, POLLIN, 0}, {to, POLLRDHUP, 0}, {from, POLLRDHUP, 0}};
  int ready;
  do ready = poll(wait, 3, -1);
  while (ready < 0 && errno == EINTR);
  if (ready <= 0 || wait[1].revents || wait[2].revents || !(wait[0].revents & POLLIN)) return -1;
  packet.b = 0;
  ssize_t sent;
  do sent = send(to, &packet, sizeof packet, MSG_NOSIGNAL);
  while (sent < 0 && errno == EINTR);
  return sent;
}

static int carry(int from, int to) {
  char data[8192];
  _Alignas(struct cmsghdr) char control[CMSG_SPACE(sizeof(int) * kMaxFds)];
  struct iovec iov = {data, sizeof data};
  struct msghdr msg = {0};
  msg.msg_iov = &iov;
  msg.msg_iovlen = 1;
  msg.msg_control = control;
  msg.msg_controllen = sizeof control;
  ssize_t n;
  do n = recvmsg(from, &msg, MSG_CMSG_CLOEXEC);
  while (n < 0 && errno == EINTR);
  if (n <= 0) return 0;
  iov.iov_len = (size_t)n;
  ssize_t sent = -1;
  if (!(msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC))) {
    msg.msg_flags = 0;
    do sent = sendmsg(to, &msg, MSG_NOSIGNAL);
    while (sent < 0 && errno == EINTR);
    if (sent < 0) sent = retry_release(from, to, data, n, &msg);
  }
  for (struct cmsghdr* c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
    if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) continue;
    if (c->cmsg_len < CMSG_LEN(0)) continue;
    int count = (int)((c->cmsg_len - CMSG_LEN(0)) / sizeof(int));
    for (int i = 0; i < count; ++i) {
      int fd;
      memcpy(&fd, CMSG_DATA(c) + i * sizeof(int), sizeof fd);
      close(fd);
    }
  }
  return sent == n;
}

int main(int argc, char** argv) {
  if (argc < 2) {
    fprintf(stderr, "usage: %s FD\n", argv[0]);
    return 2;
  }
  char* end = NULL;
  errno = 0;
  long parsed_fd = strtol(argv[1], &end, 10);
  if (errno != 0 || end == argv[1] || *end != '\0' || parsed_fd < 0 || parsed_fd > INT_MAX) {
    fprintf(stderr, "display relay: invalid fd: %s\n", argv[1]);
    return 2;
  }
  int host = (int)parsed_fd;
  struct sockaddr_un sa = {0};
  sa.sun_family = AF_UNIX;
  char name[64];
  const size_t n = idroid_display_socket_name(name, sizeof name, getenv(IDROID_COMPANION_DISPLAY_ENV) != NULL);
  if (n == 0) return 1;
  memcpy(sa.sun_path + 1, name, n);
  const socklen_t length = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + n);
  for (;;) {
    int app = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (app < 0) return 1;
    if (connect(app, (struct sockaddr*)&sa, length) == 0) {
      if (getenv(IDROID_COMPANION_DISPLAY_ENV)) {
        struct ucred peer;
        socklen_t len = sizeof peer;
        if (getsockopt(app, SOL_SOCKET, SO_PEERCRED, &peer, &len) != 0 || len != sizeof peer || peer.uid != getuid()) {
          close(app);
          return 1;
        }
      }
      struct pollfd p[2] = {{host, POLLIN, 0}, {app, POLLIN, 0}};
      int up = 1;
      while (up) {
        if (poll(p, 2, -1) < 0) {
          if (errno == EINTR) continue;
          break;
        }
        if (p[1].revents) up = carry(app, host) && !(p[1].revents & (POLLHUP | POLLERR) && !(p[1].revents & POLLIN));
        if (up && p[0].revents) {
          if (!carry(host, app)) {
            close(app);
            return 0;
          }
        }
      }
      close(app);
      return 3;
    }
    const int why = errno;
    close(app);
    struct pollfd p = {host, 0, 0};
    if (poll(&p, 1, 500) > 0 && p.revents & (POLLHUP | POLLERR)) return 0;
    if (why != ECONNREFUSED && why != ENOENT && why != EAGAIN) {
      fprintf(stderr, "display relay: connect: %s\n", strerror(why));
      return 4;
    }
  }
}
