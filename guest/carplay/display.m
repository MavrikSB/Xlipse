// SPDX-License-Identifier: GPL-3.0-or-later
#include "ftvc.h"
#include <fcntl.h>
#include <unistd.h>

static int openCarPlayStream(int width, int height, unsigned *fps) {
  (void)width;
  (void)height;
  *fps = 30;
  return open("/dev/idroid-carplay-encoder", O_RDWR | O_CLOEXEC);
}

OSStatus idroidRegisterCarPlayDisplay(void) {
  if (access("/dev/idroid-carplay-encoder", R_OK | W_OK) != 0) return 0;
  return idroidRegisterFtvcEncoder(openCarPlayStream);
}
