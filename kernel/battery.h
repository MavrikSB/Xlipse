// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <chrono>
#include <cstdint>

namespace idroid::battery {


struct Report {
  int32_t percent;
  int32_t status;
  int32_t plugged;
  int32_t present;
  int32_t temperature;
  int32_t voltage;
  int32_t current;
  int32_t charge;
  int32_t cycles;
};
inline constexpr int32_t kStatusCharging = 2, kStatusFull = 5;


void init();



void enable();
bool enabled();


bool wait_for_report();
bool wait_for_report_until(std::chrono::steady_clock::time_point deadline);


void report(const Report& r);


bool current(Report* out, int64_t* full_charge);




uint64_t add_interest(uint32_t port, const uint64_t refs[8], uint64_t service_node);
void before_fork();
void after_fork(bool child);

}
