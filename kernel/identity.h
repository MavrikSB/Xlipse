// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstdint>

namespace idroid::identity {

struct Identity {
  char machine[32] = "iPhone14,7";
  char board[32] = "D27AP";
  char target_type[32] = "D27";
  char hostname[32] = "iPhone";
  char os_build[32] = "24B156";
  char os_version[32] = "27.2.1";
  char kern_version[192] =
      "Darwin Kernel Version 27.2.0: Tue Oct 13 21:26:30 PDT 2026; root:xnu-13432.42.3~28/RELEASE_ARM64_T8110";
  uint32_t panel_width = 1170, panel_height = 2532, panel_ppi = 460;
  uint32_t cpu_subtype = 2;
  char boot_args[64] = "";
};

bool configure_device_model(const char* model);
bool model_overridden();
bool sync_mobilegestalt_mode(const char* root, unsigned width, unsigned height, bool dynamic_island);
bool configure_display(const char* spec);
unsigned display_scale();

const Identity& get();
const char* os_release();
bool phone();
bool watch();
bool vision();
bool homeview();
bool tv();
bool mac();
bool ios();
bool older();

}
