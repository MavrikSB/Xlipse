// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "mig.h"

namespace idroid::iokit {

void init_input();

bool serve(mig::Kobj kind, const mig::Request& rq, mig::ReplySpec& out);

bool disk_node(const char* name, bool* raw, uint32_t* rdev);

uint64_t user_client_trap(const uint64_t* a);

void init();

void reset_after_fork();

}
