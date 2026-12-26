// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "darwin.h"

namespace idroid::fsevents {

inline constexpr uint32_t kClone = 0x80187301u;
inline constexpr uint32_t kDeviceFilter = 0x800c7364u;
inline constexpr uint32_t kWantCompact = 0x20007365u;
inline constexpr uint32_t kWantExtended = 0x20007366u;
inline constexpr uint32_t kGetCurrentId = 0x40087367u;

inline constexpr int32_t kCreateFile = 0, kDelete = 1, kRename = 3, kCreateDir = 7;
inline constexpr int kTypes = 16;
inline constexpr int32_t kEventsDropped = 999;

inline constexpr uint32_t kModeHardLink = 1u << 31;

inline constexpr int kWatchers = 8, kMaxListed = 4096, kMaxDevices = 256, kDefaultDepth = 4096;
inline constexpr size_t kPathMax = 1024, kMinRead = 2048;

struct File {
  uint64_t ino = 0;
  int32_t dev = 0;
  uint32_t mode = 0, uid = 0, document = 0;
  bool info = false;
  bool cut = false;
  char path[kPathMax];
};

extern std::atomic<uint32_t>* g_wanted;
inline bool wanted(int32_t type) {
  return g_wanted && (g_wanted->load(std::memory_order_relaxed) >> type & 1u);
}

void init();

void post(int32_t type, int32_t pid, uint64_t time, const File& from, const File* to = nullptr);

int clone(const int8_t* list, int32_t count, int32_t depth, int* error);

uint64_t watcher(int fd);
void fd_received(int fd);

long take(uint64_t watcher, uint8_t* out, size_t cap);
void settle(uint64_t watcher, int fd, bool lost = false);

int want(uint64_t watcher, uint32_t request);
int filter_devices(uint64_t watcher, const int32_t* devices, uint32_t count);
int current_id(uint64_t watcher, uint64_t* id);

template <typename Wait, typename CopyOut, typename Settle>
long read_events(uint64_t w, int fd, uint64_t addr, size_t len, int* error, Wait&& wait, CopyOut&& copy_out,
                 Settle&& settle) {
  *error = 0;
  if (len < kMinRead) {
    *error = darwin::EINVAL_;
    return -1;
  }
  for (;;) {
    uint8_t out[4096];
    size_t total = 0;
    long n = 0;
    bool lost = false;
    while (total < len && (n = take(w, out, len - total < sizeof out ? len - total : sizeof out)) > 0) {
      if (!copy_out(addr + total, out, static_cast<size_t>(n))) {
        lost = true;
        break;
      }
      total += static_cast<size_t>(n);
    }
    settle(w, fd, lost);
    if (total || n < 0) return static_cast<long>(total);
    if (lost) {
      *error = darwin::EFAULT_;
      return -1;
    }
    if (int e = wait(fd)) {
      *error = darwin::err(e);
      return -1;
    }
  }
}

inline constexpr int kFree = -1;
inline constexpr size_t kMaxDevicesOpen = 64;

struct Devices {
  std::atomic<int> fd[kMaxDevicesOpen];

  Devices() {
    for (std::atomic<int>& f : fd) f.store(kFree, std::memory_order_relaxed);
  }

  bool has(int f) const {
    if (f < 0) return false;
    for (const std::atomic<int>& e : fd)
      if (e.load(std::memory_order_relaxed) == f) return true;
    return false;
  }

  bool note(int f) {
    if (f < 0) return false;
    if (has(f)) return true;
    for (std::atomic<int>& e : fd) {
      int free = kFree;
      if (e.compare_exchange_strong(free, f, std::memory_order_relaxed)) return true;
    }
    return false;
  }

  void forget(int f) {
    for (std::atomic<int>& e : fd) {
      int held = f;
      e.compare_exchange_strong(held, kFree, std::memory_order_relaxed);
    }
  }
};

inline Devices& devices() {
  static Devices d;
  return d;
}

inline bool note(int fd) { return devices().note(fd); }
inline void forget(int fd) { devices().forget(fd); }
inline bool is_device(int fd) { return devices().has(fd); }

inline void fd_duplicated(int from, int to) {
  if (from == to) return;
  forget(to);
  if (is_device(from)) note(to);
}

}
