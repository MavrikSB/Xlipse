// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <ctime>

#include "path.h"

namespace idroid::trap {
struct WlanState {
  bool connected = false;
  unsigned power = 0;
  char country[3]{};
  unsigned ssid_len = 0;
  uint8_t ssid[32]{}, bssid[6]{};
  int frequency = 0, rssi = 0;
  uint32_t index = 0, ipv4 = 0;
};

inline WlanState wlan_state(uint8_t (*scan)[4096] = nullptr, unsigned* count = nullptr) {
  if (count) *count = 0;
  char file[path::kMax + 32];
  snprintf(file, sizeof file, "%s/../wlan-state", path::root());
  int fd = open(file, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
  if (fd < 0) return {};
  struct stat st {};
  uint8_t p[64];
  const auto now = time(nullptr);
  bool valid = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_uid == getuid() && !(st.st_mode & 0077) &&
               st.st_mtime <= now && now - st.st_mtime <= 18 && st.st_size >= 64 && st.st_size <= 4160 &&
               !((st.st_size - 64) % 128) && read(fd, p, sizeof p) == sizeof p;
  if (valid && !memcmp(p, "WIF1", 4) && scan && count && st.st_size > 64 &&
      read(fd, *scan, st.st_size - 64) == st.st_size - 64)
    *count = (st.st_size - 64) / 128;
  close(fd);
  if (!valid || memcmp(p, "WIF1", 4) || p[4] > 1 || p[5] > 32) return {};
  WlanState result;
  result.power = p[60] <= 2 ? p[60] : 0;
  if (!p[4] || result.power == 2) {
    if (count && result.power == 2) *count = 0;
    return result;
  }
  result.connected = true;
  result.ssid_len = p[5];
  memcpy(result.ssid, p + 6, p[5]);
  memcpy(result.bssid, p + 38, 6);
  auto field = [&](int pos) {
    uint32_t v;
    memcpy(&v, p + pos, 4);
    return ntohl(v);
  };
  result.frequency = field(44);
  result.rssi = static_cast<int32_t>(field(48));
  result.index = field(52);
  memcpy(&result.ipv4, p + 56, 4);
  return result;
}
}
