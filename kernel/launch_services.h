// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>

#include <string>

namespace idroid::launch_services {

inline int forget_interrupted_load(const char* root) {
  constexpr const char* kMark = "com.apple.LaunchServices.error";
  constexpr const char* kForgiven = ".idroid-launchservices-error-removed";
  const std::string base = std::string(root) + "/private/var/mobile/Containers/Data/InternalDaemon";
  DIR* d = opendir(base.c_str());
  if (!d) return 0;
  int removed = 0;
  while (dirent* e = readdir(d)) {
    if (e->d_name[0] == '.') continue;
    const std::string caches = std::string(e->d_name) + "/Library/Caches";
    const int fd = openat(dirfd(d), caches.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) continue;
    const bool forgiven = unlinkat(fd, kForgiven, 0) == 0;
    if (!forgiven && faccessat(fd, kMark, F_OK, 0) == 0) {
      const int note = openat(fd, kForgiven, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
      if (note >= 0) {
        close(note);
        if (unlinkat(fd, kMark, 0) == 0) ++removed;
      }
    }
    close(fd);
  }
  closedir(d);
  return removed;
}

}
