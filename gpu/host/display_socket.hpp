// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace display_socket {

inline pid_t direct_parent(const char* opt, const char* relay) {
  if (!opt || strcmp(opt, "1") || relay[0] != '/' || strpbrk(relay, " \t\r\n") ||
      strcmp(strrchr(relay, '/'), "/libidroidrelay.so"))
    return 0;
  return getppid();
}

struct Link {
  int fd = -1;
  bool retry = false;
};

inline Link connect_parent(pid_t parent, const char* name) {
  if (parent <= 1 || parent != getppid()) return {};

  constexpr Link retry{-1, true};
  sockaddr_un sa = {};
  sa.sun_family = AF_UNIX;
  const size_t n = strlen(name);
  if (n >= sizeof sa.sun_path) return retry;
  memcpy(sa.sun_path + 1, name, n);
  const socklen_t len = offsetof(sockaddr_un, sun_path) + 1 + n;
  const int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  if (fd < 0) return retry;
  if (connect(fd, reinterpret_cast<sockaddr*>(&sa), len) != 0) {
    close(fd);
    return retry;
  }

  ucred peer = {};
  socklen_t size = sizeof peer;
  if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) == 0 && size == sizeof peer &&
      peer.uid == geteuid() && peer.pid == parent && getppid() == parent && fcntl(fd, F_SETFL, 0) == 0)
    return {fd, false};
  close(fd);
  return retry;
}

}
