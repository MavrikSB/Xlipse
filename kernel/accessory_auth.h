// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

namespace idroid::trap {
void ble_mac(const char*, uint8_t, const uint8_t*, const uint8_t*, uint8_t*);
inline bool accessory_key(const char* name, char* key) {
  int fd = open(name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
  if (fd < 0) return false;
  struct stat st {};
  bool ok = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_uid == getuid() && !(st.st_mode & 0077) &&
            st.st_size == 64 && read(fd, key, 64) == 64;
  close(fd);
  return ok;
}
inline bool accessory_proof(const uint8_t* a, const uint8_t* b) {
  unsigned diff = 0;
  for (unsigned i = 0; i < 32; ++i) diff |= a[i] ^ b[i];
  return !diff;
}
inline bool relay_connect(int fd, const uint8_t* record, const char* file) {
  char key[64];
  if (!accessory_key(file, key)) return false;
  int flags = fcntl(fd, F_GETFL);
  if (flags < 0) return false;
  uint16_t port;
  memcpy(&port, record + 27, 2);
  if (!port) return false;
  sockaddr_in v4{};
  v4.sin_family = AF_INET;
  v4.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  v4.sin_port = port;
  sockaddr_in6 v6{};
  v6.sin6_family = AF_INET6;
  v6.sin6_addr = in6addr_loopback;
  v6.sin6_port = port;
  bool ipv4 = record[4] == 4;
  int level = ipv4 ? IPPROTO_IP : IPPROTO_IPV6;
  int unicast = ipv4 ? IP_UNICAST_IF : IPV6_UNICAST_IF;
  unsigned off = 0;
  if (setsockopt(fd, level, unicast, &off, 4)) return false;
  auto transfer = [&](uint8_t* p, int size, bool sending) {
    pollfd f{fd, static_cast<short>(sending ? POLLOUT : POLLIN), 0};
    while (size > 0) {
      if (poll(&f, 1, 3500) <= 0) return false;
      ssize_t n = sending ? send(fd, p, size, MSG_NOSIGNAL | MSG_DONTWAIT) : recv(fd, p, size, MSG_DONTWAIT);
      if (n <= 0) return false;
      p += n;
      size -= n;
    }
    return true;
  };
  int status = ipv4 ? connect(fd, reinterpret_cast<sockaddr*>(&v4), sizeof v4)
                    : connect(fd, reinterpret_cast<sockaddr*>(&v6), sizeof v6);
  if (status && errno != EINPROGRESS) return false;
  uint8_t client[32], reply[64], mac[32], ack;
  if (getrandom(client, 32, 0) != 32 || !transfer(client, 32, true) || !transfer(reply, 64, false))
    return false;
  ble_mac(key, 5, client, record, mac);
  if (!accessory_proof(mac, reply + 32)) return false;
  ble_mac(key, 6, client, reply, mac);
  return transfer(mac, 32, true) && transfer(&ack, 1, false) && ack == 1;
}
}
