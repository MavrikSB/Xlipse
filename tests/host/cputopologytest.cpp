// SPDX-License-Identifier: GPL-3.0-or-later

#include <cstdio>
#include <cstring>

#include "cpu_topo.h"

static int failures;

static void check(bool ok, const char* what) {
  printf("%s %s\n", ok ? "ok" : "FAIL", what);
  if (!ok) ++failures;
}

int main() {
  using namespace idroid::cpu_topo;
  check(tier_for_qos(6) == 3 && tier_for_qos(9) == 3, "qos 6 and up is the top tier");
  check(tier_for_qos(5) == 2, "user-initiated qos is tier 2");
  check(tier_for_qos(4) == 1, "default qos is tier 1");
  check(tier_for_qos(3) == 0, "utility qos is tier 0");
  check(qos_from_pthread_priority(0x10ff) == 5, "user-initiated priority decodes to qos 5");
  check(qos_from_pthread_priority(0x04ff) == 3, "utility priority decodes to qos 3");
  check(qos_from_pthread_priority(0) == 0, "zero priority decodes to qos 0");
  check(tier_for_create_flags(0x090010ff) == 2, "user-initiated create flags land on tier 2");
  check(tier_for_create_flags(0x090004ff) == 0, "utility create flags land on tier 0");
  check(tier_for_create_flags(0x020010ff) == 1, "sched-only create flags keep the default tier");
  check(tier_for_create_flags(0) == 1, "flagless create keeps the default tier");
  check(tier_for_create_flags(0x08000000u) == -1, "bare qosclass flag decodes to no qos");

  cpu_set_t set{};
  int count = 0;
  parse_cpu_list("0-3,5\n", &set, &count);
  check(count == 5 && CPU_ISSET(0, &set) && CPU_ISSET(3, &set) && !CPU_ISSET(4, &set) && CPU_ISSET(5, &set),
        "cpu list parses ranges and singles");

  forget_applied_tier();
  check(t_applied_tier == -128, "applied tier cache forgets on request");
  const Info& inf = info();
  printf("topology: total %d p %d e %d heterogeneous %d proc base set %d\n", inf.total, inf.p_cpus, inf.e_cpus,
         inf.heterogeneous ? 1 : 0, g_proc_base_set ? 1 : 0);
  check(g_proc_base_set && CPU_COUNT(&g_proc_base_mask) > 0, "process base affinity captured at init");
  if (!inf.heterogeneous) {
    apply_qos_cached(5);
    check(t_applied_tier == 2, "homogeneous apply caches the tier");
    apply_qos_cached(5);
    check(t_applied_tier == 2, "homogeneous reapply keeps the cached tier");
    apply_qos_cached(3);
    check(t_applied_tier == 0, "homogeneous apply follows a tier change");
  }

  printf(failures ? "%d FAILURES\n" : "all passed\n", failures);
  return failures ? 1 : 0;
}
