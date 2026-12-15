// SPDX-License-Identifier: GPL-3.0-or-later



#pragma once
#include <atomic>
#include <cstdint>

namespace idroid::sem {


void wait(std::atomic<uint32_t>* value);


int trywait(std::atomic<uint32_t>* value);


void post(std::atomic<uint32_t>* value);

}  
