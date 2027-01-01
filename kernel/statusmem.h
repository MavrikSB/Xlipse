// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace idroid::statusmem {

struct Counts {
  uint64_t vsize = 0;
  uint64_t resident = 0;
  uint64_t peak = 0;
  uint64_t anon = 0;
  uint64_t file = 0;
  uint64_t swap = 0;
  uint64_t locked = 0;
  uint64_t ctxt_switches = 0;
  bool have_anon = false;
  bool have_file = false;
  bool have_swap = false;
};

inline Counts read(const char* text) {
  Counts c;
  if (!text) return c;
  const char* p = text;
  char key[40];
  while (*p) {
    const char* eol = strchr(p, '\n');
    const size_t len = eol ? static_cast<size_t>(eol - p) : strlen(p);
    unsigned long long kb = 0;
    if (sscanf(p, "%39s %llu", key, &kb) == 2) {
      if (!strcmp(key, "VmSize:")) c.vsize = kb * 1024ull;
      else if (!strcmp(key, "VmRSS:")) c.resident = kb * 1024ull;
      else if (!strcmp(key, "VmHWM:")) c.peak = kb * 1024ull;
      else if (!strcmp(key, "RssAnon:")) { c.anon = kb * 1024ull; c.have_anon = true; }
      else if (!strcmp(key, "RssFile:")) { c.file = kb * 1024ull; c.have_file = true; }
      else if (!strcmp(key, "VmSwap:")) { c.swap = kb * 1024ull; c.have_swap = true; }
      else if (!strcmp(key, "VmLck:")) c.locked = kb * 1024ull;
      else if (!strcmp(key, "voluntary_ctxt_switches:") ||
               !strcmp(key, "nonvoluntary_ctxt_switches:"))
        c.ctxt_switches += kb;
    }
    p += len;
    if (*p == '\n') ++p;
  }
  return c;
}

inline uint64_t internal_bytes(const Counts& c) { return c.have_anon ? c.anon : c.resident; }

inline uint64_t external_bytes(const Counts& c) { return c.have_file ? c.file : 0; }

inline uint64_t footprint_bytes(const Counts& c) {
  return c.have_anon ? c.anon + c.swap : c.resident;
}

inline uint64_t peak_at_least(uint64_t peak, uint64_t current) {
  return peak > current ? peak : current;
}

}
