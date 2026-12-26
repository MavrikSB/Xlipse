// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <CoreFoundation/CoreFoundation.h>

typedef int (*IDroidFtvcOpen)(int width, int height, unsigned *fps);

#ifdef __cplusplus
extern "C" {
#endif
OSStatus idroidRegisterFtvcEncoder(IDroidFtvcOpen openStream);
OSStatus idroidRegisterCarPlayDisplay(void);
#ifdef __cplusplus
}
#endif
