// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <sys/ucontext.h>

#include <cstdint>

namespace idroid::isa_compat {

void init();
bool emulate(ucontext_t* uc);

void note_image(uint64_t header, uint64_t len);
void note_copy(uint64_t src, uint64_t dst, uint64_t len);
void forget(uint64_t addr, uint64_t len);
void forget_all();
void reset_after_fork();

}
