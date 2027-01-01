// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <sys/resource.h>

#include <cstdint>

namespace idroid::fileport {

inline constexpr int kPrivate = 2000;
inline constexpr rlim_t kOpenFiles = 32768;
bool raise_open_files(rlimit& was, rlimit& now);
bool is_endpoint(int fd);
bool is_internal_fd(int fd);
int add_endpoint(int fd);

void init(bool try_pidfd = true);
void before_fork();
void after_fork(bool child);
void collect();

uint64_t keep(int fd);
int copy(uint64_t key, bool* duplicated = nullptr, int exec_slot = -1);
void port_gone(uint64_t key);

}
