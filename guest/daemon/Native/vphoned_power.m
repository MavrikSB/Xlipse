// SPDX-License-Identifier: GPL-3.0-or-later

#import "Include/VphonedNative.h"

#include <errno.h>

extern int reboot3(uint64_t flags, ...);
#define RB2_FULLREBOOT 0x8000000000000000ULL
#define RB_HALT 0x08

int vp_system_halt(void) {
    errno = 0;
    if (reboot3(RB2_FULLREBOOT | RB_HALT, 0) == 0) return 0;
    return errno ?: EIO;
}
