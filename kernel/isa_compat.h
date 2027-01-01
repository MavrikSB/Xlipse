// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <signal.h>
#include <sys/ucontext.h>

#include <cstdint>

namespace idroid::isa_compat {

void init();
bool emulates_address_pac();
bool emulates_generic_pac();
const uint64_t* generic_key();
void set_pacga_stubs(bool on);
void set_soft_pacga(bool on);
bool pacga_stubs();
bool emulate(ucontext_t* uc, siginfo_t* fault);

void note_image(uint64_t header, uint64_t len);
void rewrite_image(uint64_t header, uint64_t len);
void note_copy(uint64_t src, uint64_t dst, uint64_t len);
void note_code(uint64_t lo, uint64_t hi);
void forget(uint64_t addr, uint64_t len);
void forget_all();
void reset_after_fork();

}
