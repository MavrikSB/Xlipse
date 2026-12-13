// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace idroid::avc {
constexpr size_t kInput = 4096 * 2160 * 3 / 2;
constexpr size_t kOutput = 4 * 1024 * 1024;
constexpr size_t kSize = kInput + kOutput;
struct Frame {
  int64_t pts;
  uint32_t width, height, idr, sequence;
};
struct Reply { uint32_t bytes, sequence; };
inline bool valid(uint32_t w, uint32_t h) {
  return w >= 16 && h >= 16 && !(w & 1) && !(h & 1) && w <= 4096 && h <= 2160;
}
inline socklen_t address(sockaddr_un& a, const char* name) {
  if (!name || !*name || strlen(name) >= sizeof(a.sun_path)) return 0;
  a.sun_family = AF_UNIX;
  a.sun_path[0] = 0;
  memcpy(a.sun_path + 1, name, strlen(name));
  return offsetof(sockaddr_un, sun_path) + 1 + strlen(name);
}
inline bool same_uid(int fd) {
  ucred peer{};
  socklen_t len = sizeof(peer);
  return !getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &len) && peer.uid == getuid();
}
}
