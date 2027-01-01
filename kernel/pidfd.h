// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#ifdef __ANDROID__
#include <android/api-level.h>
#endif
#include <fcntl.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace idroid::pidfd {

inline bool allowed(int since) {
#ifdef __ANDROID__
  static const int api = android_get_device_api_level();
  return api < 0 || api >= since;
#else
  return true;
#endif
}

inline int open(pid_t pid) {
  if (!allowed(30)) {
    errno = ENOSYS;
    return -1;
  }
  return static_cast<int>(syscall(SYS_pidfd_open, pid, 0u));
}

inline uint64_t start_time(pid_t pid) {
  char text[512];
  snprintf(text, sizeof text, "/proc/%d/stat", pid);
  int fd = ::open(text, O_RDONLY | O_CLOEXEC);
  if (fd < 0) return 0;
  ssize_t n = read(fd, text, sizeof text - 1);
  close(fd);
  text[n > 0 ? n : 0] = 0;
  char* p = strrchr(text, ')');
  for (int field = 2; p && field < 22; ++field) p = strchr(p + 1, ' ');
  return p ? strtoull(p, nullptr, 10) : 0;
}

inline int duplicate(pid_t pid, int fd, const uint64_t* started = nullptr) {
  if (!allowed(31)) {
    errno = ENOSYS;
    return -1;
  }
  int pfd = open(pid);
  if (pfd < 0) return -1;
  int copy = -1;
  if (started && (!*started || start_time(pid) != *started)) errno = ESRCH;
  else copy = static_cast<int>(syscall(SYS_pidfd_getfd, pfd, fd, 0u));
  int err = errno;
  close(pfd);
  errno = err;
  return copy;
}

}
