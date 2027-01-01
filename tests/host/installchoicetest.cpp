// SPDX-License-Identifier: GPL-3.0-or-later

#include <cstdio>

#include "../../guest/installer/install_choice.h"

static int failures;

static void check(bool ok, const char* what) {
  printf("%s %s\n", ok ? "ok" : "FAIL", what);
  if (!ok) ++failures;
}

static struct idroid_installed_facts facts(int bundles, int matching, int container_existed,
                                           int container_listed) {
  struct idroid_installed_facts f;
  f.bundles = bundles;
  f.matching = matching;
  f.container_existed = container_existed;
  f.container_listed = container_listed;
  return f;
}

int main() {
  {
    struct idroid_installed_facts f = facts(0, 0, 1, 1);
    check(idroid_installed_choose(&f) == IDROID_INSTALLED_NONE,
          "a container that was looked in and holds no bundle is a fresh install");
  }
  {
    struct idroid_installed_facts f = facts(0, 0, 0, 0);
    check(idroid_installed_choose(&f) == IDROID_INSTALLED_NONE,
          "no container is a fresh install");
  }
  {
    struct idroid_installed_facts f = facts(1, 1, 1, 1);
    check(idroid_installed_choose(&f) == IDROID_INSTALLED_FOUND,
          "the bundle that matches is the installed copy");
  }
  {
    struct idroid_installed_facts f = facts(2, 2, 1, 1);
    check(idroid_installed_choose(&f) == IDROID_INSTALLED_FOUND,
          "two bundles that both match are answered with the first, as before");
  }
  {
    struct idroid_installed_facts f = facts(1, 0, 1, 1);
    check(idroid_installed_choose(&f) == IDROID_INSTALLED_REFUSE,
          "a container that holds a bundle which is not the payload's refuses, as before");
  }
  {
    struct idroid_installed_facts f = facts(0, 0, 1, 0);
    check(idroid_installed_choose(&f) == IDROID_INSTALLED_REFUSE,
          "a container that could not be listed refuses, as before");
  }
  {
    struct idroid_installed_facts f = facts(1, 1, 0, 0);
    check(idroid_installed_choose(&f) == IDROID_INSTALLED_FOUND,
          "a matching bundle found outside a container is the installed copy");
  }
  {
    check(idroid_installed_look_in_owner(1, 0, 1),
          "an extension with no bundle and a named containing app is looked for in its container");
    check(!idroid_installed_look_in_owner(0, 0, 1),
          "an app is not looked for in a containing app's container");
    check(!idroid_installed_look_in_owner(1, 1, 1),
          "an extension LaunchServices named is not looked for again");
    check(!idroid_installed_look_in_owner(1, 0, 0),
          "an extension whose containing app is not named cannot be looked for");
  }
  {
    check(idroid_installed_choose(NULL) == IDROID_INSTALLED_REFUSE,
          "no facts at all refuses rather than sign a fresh install");
  }

  if (failures) {
    printf("%d checks failed\n", failures);
    return 1;
  }
  printf("done\n");
  return 0;
}
