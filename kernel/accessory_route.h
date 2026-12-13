// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <cstddef>
#include <cstdio>
#include <cstring>

#include "accessory_auth.h"
#include "path.h"

namespace idroid::trap {
inline bool accessory_route(int fd, sockaddr_storage& destination, bool* relayed = nullptr) {
  const auto family = destination.ss_family;
  if (family != AF_INET && family != AF_INET6) return true;
  const auto& v4 = reinterpret_cast<const sockaddr_in&>(destination);
  auto& v6 = reinterpret_cast<sockaddr_in6&>(destination);
  if (family == AF_INET ? (ntohl(v4.sin_addr.s_addr) >> 24) == 127 : IN6_IS_ADDR_LOOPBACK(&v6.sin6_addr))
    return true;
  char file[path::kMax + 32];
  snprintf(file, sizeof file, "%s/../accessory-route", path::root());
  int f = open(file, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (f < 0) return true;
  constexpr size_t request_size = 63;
  unsigned char directive[request_size];
  ssize_t n = read(f, directive, sizeof directive);
  close(f);
  bool relay = n == 32 && !memcmp(directive, "IDR2", 4);
  if (!relay && (n != request_size || memcmp(directive, "IDR1", 4))) return true;
  uid_t owner = getuid();
  const size_t bytes = family == AF_INET ? 4 : 16;
  const void* address = family == AF_INET ? static_cast<const void*>(&v4.sin_addr) : &v6.sin6_addr;
  if (directive[4] != bytes || memcmp(directive + 5, address, bytes) ||
      memcmp(directive + 21, family == AF_INET ? &v4.sin_port : &v6.sin6_port, 2))
    return true;
  int type = 0;
  socklen_t size = sizeof type;
  if (getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &size)) return false;
  if (type != SOCK_STREAM) return true;
  uint32_t index;
  memcpy(&index, directive + 23, 4);
  index = ntohl(index);
  if (!index) return false;
  if (relay) {
    if (!relayed) return false;
    snprintf(file, sizeof file, "%s/../ble.key", path::root());
    *relayed = relay_connect(fd, directive, file);
    if (!*relayed) shutdown(fd, SHUT_RDWR);
    return *relayed;
  }
  sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  memcpy(addr.sun_path + 1, directive + 27, 36);
  int control = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  if (control < 0) return false;
  auto attach = [&]() {
    if (connect(control, reinterpret_cast<sockaddr*>(&addr), offsetof(sockaddr_un, sun_path) + 37))
      return false;
    ucred peer{};
    socklen_t len = sizeof peer;
    if (getsockopt(control, SOL_SOCKET, SO_PEERCRED, &peer, &len) || peer.uid != owner) return false;
    alignas(cmsghdr) char buf[CMSG_SPACE(sizeof(int))]{};
    iovec iov{directive, request_size};
    msghdr msg{};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = buf;
    msg.msg_controllen = sizeof buf;
    auto* c = CMSG_FIRSTHDR(&msg);
    c->cmsg_level = SOL_SOCKET;
    c->cmsg_type = SCM_RIGHTS;
    c->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(c), &fd, sizeof fd);
    if (sendmsg(control, &msg, MSG_NOSIGNAL) != request_size) return false;
    pollfd wait{control, POLLIN, 0};
    unsigned char result = 0;
    return poll(&wait, 1, 1000) > 0 && recv(control, &result, 1, 0) == 1 && result == 1;
  };
  bool ok = attach();
  close(control);
  if (!ok) return false;
  if (family == AF_INET6 && IN6_IS_ADDR_LINKLOCAL(&v6.sin6_addr)) v6.sin6_scope_id = index;
  const uint32_t host = htonl(index);
  return !setsockopt(fd, family == AF_INET ? IPPROTO_IP : IPPROTO_IPV6,
                     family == AF_INET ? IP_UNICAST_IF : IPV6_UNICAST_IF, &host, sizeof host);
}
}
