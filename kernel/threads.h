// SPDX-License-Identifier: GPL-3.0-or-later



#pragma once
#include <cstdint>
#include <ucontext.h>

#include "trap.h"

namespace idroid::threads {

struct GuestRegs {
  uint64_t x[8];
  uint64_t sp, pc, x18;
};


struct Registration {
  uint64_t thread_start, wqthread, pthread_size;
  uint64_t dispatchqueue_offset;
  uint32_t tsd_offset;
  uint32_t mach_thread_self_offset;  
};
extern Registration g_reg;


int spawn(const GuestRegs& r, uint32_t thread_port);

trap::Sys bsdthread_create(trap::Ctx& c, const uint64_t* a);
trap::Sys bsdthread_terminate(trap::Ctx& c, const uint64_t* a);
trap::Sys workq_kernreturn(trap::Ctx& c, const uint64_t* a);



void reset_after_fork();

void kill_others();






extern bool g_qos_nice;

void qos_nice_init();


void qos_nice_apply(uint32_t qos);

void qos_nice_background(bool background);


void kevent_request(bool manager);

void workloop_request(uint64_t id, int32_t qos);

}  
