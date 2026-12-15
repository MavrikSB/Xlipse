// SPDX-License-Identifier: GPL-3.0-or-later






#pragma once
#include <cstdint>
#include <string>

#include "iosurface.h"

namespace idroid::scaler {


int32_t method(uint32_t selector, const std::string& in);


struct Rect {
  float x, y, w, h;
};

struct Box {
  uint32_t x, y, w, h;
};



inline constexpr uint32_t kMirrorX = 1, kMirrorY = 2, kTurn = 4;




bool knows(const iosurface::Props& p);





void copy(const iosurface::Props& s, const uint8_t* sp, Rect from, const iosurface::Props& d, uint8_t* dp, Box to,
          uint32_t transform, bool over = false);

}  
