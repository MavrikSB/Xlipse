// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <sched.h>

#include <cerrno>
#include <cstring>

namespace idroid::all_cpus {

struct Affinity {
  int (*get)(pid_t, size_t, cpu_set_t*) = sched_getaffinity;
  int (*set)(pid_t, size_t, const cpu_set_t*) = sched_setaffinity;
};

struct Taken {
  int before = 0, after = 0;
  int error = 0;
  bool widened() const { return !error && after > before; }
};

inline Taken take(const Affinity& sys = {}) {
  Taken t;
  cpu_set_t was, now, all;
  if (sys.get(0, sizeof was, &was)) {
    t.error = errno;
    return t;
  }
  t.before = t.after = CPU_COUNT(&was);
  memset(&all, 0xff, sizeof all);
  if (sys.set(0, sizeof all, &all)) t.error = errno;
  else if (sys.get(0, sizeof now, &now)) t.error = errno;
  else t.after = CPU_COUNT(&now);
  return t;
}

}
