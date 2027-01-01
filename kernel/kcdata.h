// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstdint>

namespace idroid::kcdata {

struct CrashInfo {
  int32_t darwin_sig = 0;
  int32_t exc_type = 10;
  int64_t code0 = 0;
  int64_t code1 = 0;
  uint64_t fault_addr = 0;
  uint64_t x[29] = {};
  uint64_t fp = 0;
  uint64_t lr = 0;
  uint64_t sp = 0;
  uint64_t pc = 0;
  uint32_t cpsr = 0;
  uint64_t thread_id = 0;
  const char* thread_name = nullptr;
};

void init();

uint64_t create(const uint8_t* data, uint32_t size);

int map_into_self(uint64_t slot, uint64_t* addr_out, uint64_t* size_out);

void port_gone(uint64_t slot);

bool report_crash(const CrashInfo& info);

}
