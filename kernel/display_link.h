// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <stdint.h>

#define IDROID_DISPLAY_LINK_NAME "idroid-display"

enum {
  kDisplayBuffer = 0x46424449,
  kDisplayFrame = 0x52464449,
  kDisplayReleased = 0x4c524449,
  kDisplayShowing = 0x48534449,
};

enum {
  kDisplayAcquireFence = 1u << 0,
  kDisplayReleaseFences = 1u << 1,
  kDisplayReleaseFence = 1u << 0,
};

enum { kDisplayVersion = 1 };

struct DisplayPacket {
  uint32_t magic;
  uint32_t a, b, c, d;
};
