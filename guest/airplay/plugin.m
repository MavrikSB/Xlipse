// SPDX-License-Identifier: GPL-3.0-or-later

#include <CoreMedia/CoreMedia.h>
#include <stdlib.h>
#include <string.h>

#include "../camera/encoder.h"
#include "../carplay/ftvc.h"

__attribute__((visibility("default"))) void H264H7EncoderRegister(void) {
  const char *prog = getprogname();
  if (!prog) return;
  if (!strcmp(prog, "avconferenced")) {
    registerVideoEncoder(kCMVideoCodecType_HEVC, @"com.apple.videotoolbox.videoencoder.hevc");
    return;
  }
  if (!strcmp(prog, "airplayd")) idroidRegisterCarPlayDisplay();
}
