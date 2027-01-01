// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef IDROID_INSTALL_CHOICE_H
#define IDROID_INSTALL_CHOICE_H

#ifdef __cplusplus
extern "C" {
#endif

enum idroid_installed_choice {
  IDROID_INSTALLED_NONE = 0,
  IDROID_INSTALLED_FOUND = 1,
  IDROID_INSTALLED_REFUSE = 2
};

struct idroid_installed_facts {
  int bundles;
  int matching;
  int container_existed;
  int container_listed;
};

static inline enum idroid_installed_choice idroid_installed_choose(
    const struct idroid_installed_facts* facts) {
  if (!facts) return IDROID_INSTALLED_REFUSE;
  if (facts->matching >= 1) return IDROID_INSTALLED_FOUND;
  if (!facts->container_existed) return IDROID_INSTALLED_NONE;
  if (!facts->container_listed) return IDROID_INSTALLED_REFUSE;
  if (facts->bundles == 0) return IDROID_INSTALLED_NONE;
  return IDROID_INSTALLED_REFUSE;
}

static inline int idroid_installed_look_in_owner(int is_extension, int bundle_found,
                                                 int owner_named) {
  return is_extension && !bundle_found && owner_named;
}

#ifdef __cplusplus
}
#endif

#endif
