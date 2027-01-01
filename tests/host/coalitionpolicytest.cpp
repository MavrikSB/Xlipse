// SPDX-License-Identifier: GPL-3.0-or-later

#include <unistd.h>

#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "../../kernel/proc.h"
#include "../../kernel/shm.h"

namespace idroid {
uint32_t g_log_mask = 0;
char g_exe_path[1024];
void logf(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc('\n', stderr);
}
[[noreturn]] void fatal(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc('\n', stderr);
  abort();
}
}

using namespace idroid;

static int failures;

static void check(bool ok, const char* what) {
  if (!ok) {
    fprintf(stderr, "FAIL %s\n", what);
    ++failures;
  } else {
    printf("ok %s\n", what);
  }
}

int main() {
  shm::init();
  proc::init_first(getpid());

  uint64_t ids[2] = {0, 0};
  if (!proc::coalition_of_pid(proc::self_pid(), ids)) fatal("coalition_of_pid: no coalition");
  const uint64_t resource = ids[0], jetsam = ids[1];
  check(resource != 0 && jetsam != 0 && resource != jetsam,
        "the caller has a resource and a jetsam coalition of its own");

  check(proc::coalition_type_of(jetsam) == proc::kCoalitionJetsam, "the jetsam id is a jetsam type");
  check(proc::coalition_type_of(resource) == proc::kCoalitionResource,
        "the resource id is a resource type");
  check(proc::coalition_type_of(0) == -1, "coalition id 0 belongs to nobody");
  check(proc::coalition_type_of(1ull << 40) == -1, "an id no process carries belongs to nobody");

  check(proc::coalition_policy_set(jetsam, proc::kCoalitionPolicySuppress,
                                   proc::kCoalitionPolicySuppressNone) == 0,
        "the coalition's policy is set to SUPPRESS_NONE");
  check(proc::coalition_policy_set(jetsam, proc::kCoalitionPolicySuppress,
                                   proc::kCoalitionPolicySuppressDarwinBg) == 0,
        "the coalition's policy is set to SUPPRESS_DARWIN_BG");

  uint64_t after[2] = {0, 0};
  check(proc::coalition_of_pid(proc::self_pid(), after) && after[0] == resource && after[1] == jetsam,
        "an allowed call leaves the caller's coalitions as they were");

  check(proc::coalition_policy_set(jetsam, proc::kCoalitionPolicySuppress + 1,
                                   proc::kCoalitionPolicySuppressNone) == EINVAL,
        "an unknown flavor is EINVAL");
  check(proc::coalition_policy_set(jetsam, proc::kCoalitionPolicySuppressNone,
                                   proc::kCoalitionPolicySuppressNone) == EINVAL,
        "flavor 0 is not a policy flavor, so EINVAL");
  check(proc::coalition_policy_set(jetsam, proc::kCoalitionPolicySuppress, 2) == EINVAL,
        "a value outside the suppress pair is EINVAL");

  check(proc::coalition_policy_set(resource, proc::kCoalitionPolicySuppress,
                                   proc::kCoalitionPolicySuppressDarwinBg) == ENOTSUP,
        "a resource coalition has no suppress policy, so ENOTSUP");

  check(proc::coalition_policy_set(1ull << 40, proc::kCoalitionPolicySuppress,
                                   proc::kCoalitionPolicySuppressDarwinBg) == ESRCH,
        "an id with no live process is ESRCH");
  check(proc::coalition_policy_set(0, proc::kCoalitionPolicySuppress,
                                   proc::kCoalitionPolicySuppressDarwinBg) == ESRCH,
        "coalition id 0 is ESRCH");

  if (failures) {
    printf("%d checks failed\n", failures);
    return 1;
  }
  printf("done\n");
  return 0;
}
