// SPDX-License-Identifier: GPL-3.0-or-later

// Host test of the records proc_info's thread queries answer with: struct
// proc_threadinfo's fields where XNU's bsd/sys/proc_info.h has them, and the
// thread-id list cut to the caller's buffer.
//   scripts/test-host.sh
#include <cstdio>
#include <cstring>

#include "../../kernel/threadinfo.h"

using namespace idroid;

static int failures;

static void check(bool ok, const char* what) {
  printf("%s %s\n", ok ? "ok" : "FAIL", what);
  if (!ok) ++failures;
}

template <typename T>
static T at(const uint8_t* b, size_t off) {
  T value{};
  std::memcpy(&value, b + off, sizeof value);
  return value;
}

int main() {
  check(threadinfo::kProcThreadInfoSize == 112, "struct proc_threadinfo is 112 bytes");

  threadinfo::Facts facts;
  facts.user_time = 0x1122334455667788ull;
  facts.system_time = 0x99aabbccddeeff00ull;
  facts.cpu_usage = 12;
  facts.policy = 1;
  facts.run_state = 3;
  facts.flags = 2;
  facts.sleep_time = 7;
  facts.curpri = 31;
  facts.priority = 32;
  facts.maxpriority = 63;
  facts.name = "m2v-submit";
  uint8_t b[threadinfo::kProcThreadInfoSize];
  threadinfo::fill(b, facts);
  check(at<uint64_t>(b, 0) == facts.user_time, "pth_user_time at 0");
  check(at<uint64_t>(b, 8) == facts.system_time, "pth_system_time at 8");
  check(at<int32_t>(b, 16) == 12, "pth_cpu_usage at 16");
  check(at<int32_t>(b, 20) == 1, "pth_policy at 20");
  check(at<int32_t>(b, 24) == 3, "pth_run_state at 24");
  check(at<int32_t>(b, 28) == 2, "pth_flags at 28");
  check(at<int32_t>(b, 32) == 7, "pth_sleep_time at 32");
  check(at<int32_t>(b, 36) == 31, "pth_curpri at 36");
  check(at<int32_t>(b, 40) == 32, "pth_priority at 40");
  check(at<int32_t>(b, 44) == 63, "pth_maxpriority at 44");
  check(!std::strcmp(reinterpret_cast<const char*>(b + 48), "m2v-submit"), "pth_name at 48");

  char long_name[80];
  std::memset(long_name, 'n', sizeof long_name);
  long_name[79] = 0;
  facts.name = long_name;
  threadinfo::fill(b, facts);
  check(at<char>(b, 48) == 'n' && at<char>(b, 110) == 'n' && at<char>(b, 111) == 0,
        "a name is cut to 63 bytes and keeps its NUL");

  std::memset(b, 0xff, sizeof b);
  facts.name = nullptr;
  threadinfo::fill(b, facts);
  bool zero = true;
  for (size_t i = 48; i < sizeof b; ++i) zero = zero && b[i] == 0;
  check(zero, "no name leaves the name field zeroed");

  check(threadinfo::ids_fit(24, 3) == 3, "all three ids fit in 24 bytes");
  check(threadinfo::ids_fit(12, 3) == 1, "a 12-byte buffer takes one id");
  check(threadinfo::ids_fit(0, 3) == 0, "no buffer takes none");
  check(threadinfo::ids_fit(24, 1) == 1, "one id takes 8 bytes");
  check(threadinfo::ids_fit(25, 3) == 3, "a partial id's bytes are not one");

  if (failures) {
    printf("procthreadtest: %d failed\n", failures);
    return 1;
  }
  printf("procthreadtest: all ok\n");
  return 0;
}
