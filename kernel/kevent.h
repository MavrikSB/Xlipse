// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstdint>

#include "trap.h"

namespace idroid::kevent {

trap::Sys kqueue_create();
void socket_connecting(int fd);
void fd_closed(int fd);
void fd_replaced(int fd);
trap::Sys workloop_ctl(const uint64_t* a);
void reset_after_fork();
trap::Sys kevent(trap::Ctx& c, int which, const uint64_t* a);

int workq_collect(uint64_t changes, int nchanges, uint64_t list, uint64_t data_buf,
                  uint64_t data_size, uint64_t* data_left, bool manager);

int workloop_collect(uint64_t id, uint64_t changes, int nchanges, uint64_t list,
                     uint64_t data_buf, uint64_t data_size, uint64_t* data_left, bool returning,
                     uint32_t thread);

void workq_apply(uint64_t changes, int nchanges);

bool workq_pending(bool manager);

void dump_recent();

}
