// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace idroid { struct ThreadHost; }

namespace idroid::sensors {



struct __attribute__((packed)) Fix {
  double latitude, longitude;
  float altitude;
  float horizontal_accuracy;
  float vertical_accuracy;
  float speed;
  float course;
};
static_assert(sizeof(Fix) == 36);




struct __attribute__((packed)) Report {
  Fix fix;
  int64_t boottime_ns;
};
static_assert(sizeof(Report) == 44);


inline constexpr char kReaderEntitlement[] = "dev.idroid.location.read";


void init();



void report_location(const Report& r);



bool location(Fix* out, uint32_t* generation, int64_t* age_ms);



bool wait_location(uint32_t seen_generation, int timeout_ms, Fix* out, uint32_t* generation,
                   int64_t* age_ms, ThreadHost* th = nullptr);

}
