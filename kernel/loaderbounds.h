// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef IDROID_KERNEL_LOADERBOUNDS_H
#define IDROID_KERNEL_LOADERBOUNDS_H

#include <cstdint>

namespace idroid::loader {

constexpr bool segment_in_file(uint64_t fileoff, uint64_t filesize, uint64_t limit) {
  return filesize == 0 || (fileoff <= limit && filesize <= limit - fileoff);
}

}

#endif
