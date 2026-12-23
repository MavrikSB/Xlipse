// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "fileport.h"
#include "path.h"

namespace idroid::iokit_package {

inline constexpr uint32_t kMagic = 0x534b4449;
inline constexpr uint32_t kOpen = 1;
inline constexpr uint32_t kMethod = 2;
inline constexpr uint32_t kMaxScalars = 16;
inline constexpr uint32_t kMaxBytes = 1u << 20;

inline constexpr int kTimeoutSeconds = 10;

inline constexpr int32_t kNotReady = static_cast<int32_t>(0xe00002d8);
inline constexpr int32_t kNotAttached = static_cast<int32_t>(0xe00002d9);
inline constexpr int32_t kTimeout = static_cast<int32_t>(0xe00002d6);
inline constexpr int32_t kIPCError = static_cast<int32_t>(0xe00002bf);
inline constexpr int32_t kTooLarge = static_cast<int32_t>(0xe00002c4);

struct Header {
  uint32_t magic, kind, pid, code, scalars, bytes, scalars_wanted, bytes_wanted;
};
struct Answer {
  uint32_t magic;
  int32_t result;
  uint32_t scalars, bytes;
};

inline bool send_all(int fd, const void* data, size_t n) {
  const char* p = static_cast<const char*>(data);
  while (n) {
    ssize_t w = ::send(fd, p, n, MSG_NOSIGNAL);
    if (w < 0 && errno == EINTR) continue;
    if (w == 0) {
      errno = 0;
      return false;
    }
    if (w < 0) return false;
    p += w;
    n -= static_cast<size_t>(w);
  }
  return true;
}

inline bool recv_all(int fd, void* data, size_t n) {
  char* p = static_cast<char*>(data);
  while (n) {
    ssize_t r = ::recv(fd, p, n, 0);
    if (r < 0 && errno == EINTR) continue;
    if (r == 0) {
      errno = 0;
      return false;
    }
    if (r < 0) return false;
    p += r;
    n -= static_cast<size_t>(r);
  }
  return true;
}



inline int32_t exchange(int fd, uint32_t kind, uint32_t pid, uint32_t code, const std::vector<uint64_t>& scalars,
                        const std::string& bytes, uint32_t scalars_wanted, uint32_t bytes_wanted,
                        std::vector<uint64_t>* out_scalars, std::vector<uint8_t>* out_bytes, bool* broken) {
  *broken = true;
  if (scalars.size() > kMaxScalars || bytes.size() > kMaxBytes) {
    *broken = false;
    return kTooLarge;
  }
  if (scalars_wanted > kMaxScalars) scalars_wanted = kMaxScalars;
  if (bytes_wanted > kMaxBytes) bytes_wanted = kMaxBytes;
  const Header h = {kMagic, kind, pid, code, static_cast<uint32_t>(scalars.size()),
                    static_cast<uint32_t>(bytes.size()), scalars_wanted, bytes_wanted};
  if (!send_all(fd, &h, sizeof h) || !send_all(fd, scalars.data(), 8 * scalars.size()) ||
      !send_all(fd, bytes.data(), bytes.size()))
    return errno == EAGAIN || errno == EWOULDBLOCK ? kTimeout : kNotAttached;
  Answer a;
  if (!recv_all(fd, &a, sizeof a)) return errno == EAGAIN || errno == EWOULDBLOCK ? kTimeout : kNotAttached;
  if (a.magic != kMagic || a.scalars > scalars_wanted || a.bytes > bytes_wanted) return kIPCError;
  out_scalars->assign(a.scalars, 0);
  out_bytes->assign(a.bytes, 0);
  if (!recv_all(fd, out_scalars->data(), 8 * size_t{a.scalars}) || !recv_all(fd, out_bytes->data(), a.bytes))
    return errno == EAGAIN || errno == EWOULDBLOCK ? kTimeout : kNotAttached;
  *broken = false;
  return a.result;
}



inline int connect_guest(const char* guest_socket) {
  char host[path::kMax];
  if (path::resolve(guest_socket, true, host) != 0) return -1;
  sockaddr_un un = {};
  un.sun_family = AF_UNIX;
  int dir = -1;
  const size_t n = strlen(host);
  if (n < sizeof un.sun_path) {
    memcpy(un.sun_path, host, n + 1);
  } else {

    char* slash = strrchr(host, '/');
    if (!slash) return -1;
    *slash = 0;
    dir = ::open(host, O_PATH | O_DIRECTORY | O_CLOEXEC);
    if (dir < 0) return -1;
    if (snprintf(un.sun_path, sizeof un.sun_path, "/proc/self/fd/%d/%s", dir, slash + 1) >=
        static_cast<int>(sizeof un.sun_path)) {
      ::close(dir);
      return -1;
    }
  }
  int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd >= 0) {
    const timeval limit = {kTimeoutSeconds, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof limit);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&un), sizeof un) != 0) {
      ::close(fd);
      fd = -1;
    }
  }
  if (dir >= 0) ::close(dir);
  if (fd < 0) return -1;
  const int high = fcntl(fd, F_DUPFD_CLOEXEC, fileport::kPrivate);
  ::close(fd);
  return high;
}



inline int open(const char* guest_socket, const std::string& cls, uint32_t pid, uint32_t type, int32_t* result) {
  int fd = connect_guest(guest_socket);
  if (fd < 0) {
    *result = kNotReady;
    return -1;
  }
  std::vector<uint64_t> scalars;
  std::vector<uint8_t> bytes;
  bool broken;
  *result = exchange(fd, kOpen, pid, type, {}, cls, 0, 0, &scalars, &bytes, &broken);
  if (*result != 0) {
    ::close(fd);
    return -1;
  }
  return fd;
}

}
