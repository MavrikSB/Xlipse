// SPDX-License-Identifier: GPL-3.0-or-later






#include <CoreMedia/CoreMedia.h>
#include <stdlib.h>
#include <string.h>

#include "../camera/encoder.h"

__attribute__((visibility("default"))) void H264H7EncoderRegister(void) {

  if (strcmp(getprogname(), "avconferenced")) return;


  registerVideoEncoder(kCMVideoCodecType_HEVC, @"com.apple.videotoolbox.videoencoder.hevc");
}
