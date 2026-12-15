// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <string_view>

namespace idroid::download {





inline bool staging(std::string_view path) {
  return path.find("/Library/Safari/Downloads/") != path.npos;
}

inline bool writer(const char* exe, const char* path, int flags) {
  return (flags & (O_ACCMODE | O_CREAT | O_EXCL)) == (O_WRONLY | O_CREAT | O_EXCL) &&
         std::string_view(exe).ends_with("/com.apple.WebKit.Networking") && staging(path);
}

inline bool importing(const char* exe, const char* path) {
  return std::string_view(exe).ends_with("/com.apple.DocumentManagerCore.Downloads") && staging(path);
}



inline int lock_writer(int fd, const char* path) {
  if (flock(fd, LOCK_EX | LOCK_NB) == 0) return 0;
  int error = errno;
  struct stat opened, named;
  if (fstat(fd, &opened) == 0 && lstat(path, &named) == 0 &&
      opened.st_dev == named.st_dev && opened.st_ino == named.st_ino)
    unlink(path);
  return error;
}





inline int snapshot(int fd, struct stat& st) {
  for (int tries = 0; flock(fd, LOCK_SH | LOCK_NB) != 0; ++tries) {
    if (errno != EWOULDBLOCK) return errno;
    if (tries == 200) return ETIMEDOUT;
    usleep(5000);
  }
  return fstat(fd, &st) == 0 ? 0 : errno;
}

}  
