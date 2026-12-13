// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "iosurface.h"
#include <algorithm>
#include <cstring>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

namespace idroid::iosurface {

inline bool can_scale(const Props& s, const Props& d) {
  auto fits = [](uint64_t length, uint64_t off, uint64_t stride, uint64_t width, uint64_t rows) {
    return off <= length && stride >= width && stride && rows <= (length - off) / stride;
  };
  const Plane& y = d.planes[0];
  const Plane& uv = d.planes[1];
  return s.pixel_format == 0x42475241 && !s.plane_count && s.bytes_per_element == 4 &&
         d.pixel_format == 0x34323066 && d.plane_count == 2 &&
         s.width && s.height && d.width && d.height && !(d.width % 2) && !(d.height % 2) &&
         s.width <= 16384 && s.height <= 16384 && d.width <= 16384 && d.height <= 16384 &&
         fits(s.alloc_size, 0, s.bytes_per_row, s.width * 4, s.height) &&
         fits(d.alloc_size, y.offset, y.bytes_per_row, d.width, d.height) &&
         y.offset + y.bytes_per_row * d.height <= uv.offset &&
         fits(d.alloc_size, uv.offset, uv.bytes_per_row, d.width, d.height / 2);
}

template <bool vectorize>
inline void scale_rows(const Props& s, const uint8_t* pixels, const Props& d, uint8_t* out,
                       uint32_t first, uint32_t end) {
  const Plane& y = d.planes[0];
  const Plane& uv = d.planes[1];
  auto byte = [](int v) { return static_cast<uint8_t>(v < 0 ? 0 : v > 255 ? 255 : v); };
  const bool same_width = vectorize && s.width == d.width;
  std::vector<uint32_t> xmap;
  if (!same_width) {
    xmap.resize(d.width);
    for (uint32_t x = 0; x < d.width; ++x) xmap[x] = 4 * (((2 * x + 1) * s.width) / (2 * d.width));
  }
#if defined(__ARM_NEON) && defined(__aarch64__)
  const bool enlarge = vectorize && s.width >= 16 && s.width < d.width;
  struct Window {
    uint32_t base;
    uint8_t lanes[16];
  };
  std::vector<Window> windows;
  if (enlarge) {
    windows.resize(d.width / 16);
    for (uint32_t x = 0; x + 16 <= d.width; x += 16) {
      auto& window = windows[x / 16];
      window.base = std::min<uint32_t>(xmap[x], 4 * (s.width - 16));
      for (unsigned i = 0; i < 16; ++i)
        window.lanes[i] = (xmap[x + i] - window.base) / 4;
    }
  }
#endif
  for (uint32_t j = first; j < end; j += 2) {
    auto* chroma = out + uv.offset + (j / 2) * uv.bytes_per_row;
    const uint8_t* rows[2];
    for (int k = 0; k < 2; ++k)
      rows[k] = pixels + (((2 * (j + k) + 1) * s.height) / (2 * d.height)) * s.bytes_per_row;
    uint32_t x = 0;
#if defined(__ARM_NEON)
    if constexpr (vectorize) {
      auto luma = [](uint8x8_t b, uint8x8_t g, uint8x8_t r) {
        auto sum = vmull_u8(b, vdup_n_u8(29));
        sum = vmlal_u8(sum, g, vdup_n_u8(150));
        return vrshrn_n_u16(vmlal_u8(sum, r, vdup_n_u8(77)), 8);
      };
      auto convert = [&](const uint8_t* row, uint8_t* dst) {
        uint8x16x4_t p;
        if (same_width) {
          p = vld4q_u8(row + x * 4);
#if defined(__aarch64__)
        } else if (enlarge) {
          const auto& window = windows[x / 16];
          p = vld4q_u8(row + window.base);
          auto indices = vld1q_u8(window.lanes);
          for (int i = 0; i < 3; ++i) p.val[i] = vqtbl1q_u8(p.val[i], indices);
#endif
        } else {
          alignas(16) uint8_t samples[64];
          for (unsigned i = 0; i < 16; ++i)
            std::memcpy(samples + i * 4, row + xmap[x + i], 4);
          p = vld4q_u8(samples);
        }
        auto b = p.val[0], g = p.val[1], r = p.val[2];
        auto lo = luma(vget_low_u8(b), vget_low_u8(g), vget_low_u8(r));
        auto hi = luma(vget_high_u8(b), vget_high_u8(g), vget_high_u8(r));
        vst1q_u8(dst, vcombine_u8(lo, hi));
        return p;
      };
      auto channel = [](int16x8_t pos, int16x8_t g, int16x8_t neg, int16_t c) {
        auto diff = vqdmulhq_n_s16(vsubq_s16(g, neg), c << 8);
        auto base = vaddq_s16(vdupq_n_s16(128 << 3), vsubq_s16(pos, g));
        return vqrshrun_n_s16(vaddq_s16(base, diff), 3);
      };
      auto* top = out + y.offset + j * y.bytes_per_row;
      for (; x + 16 <= d.width; x += 16) {
        auto a = convert(rows[0], top + x);
        auto b = convert(rows[1], top + y.bytes_per_row + x);
        auto block = [&](int c) {
          return vreinterpretq_s16_u16(vpadalq_u8(vpaddlq_u8(a.val[c]), b.val[c]));
        };
        auto blue = block(0), green = block(1), red = block(2);
        uint8x8x2_t pair = {{channel(blue, green, red, 43), channel(red, green, blue, 21)}};
        vst2_u8(chroma + x, pair);
      }
    }
#endif
    for (; x < d.width; x += 2) {
      int r = 0, g = 0, blue = 0;
      for (int k = 0; k < 2; ++k) {
        auto* luma = out + y.offset + (j + k) * y.bytes_per_row;
        for (int i = 0; i < 2; ++i) {
          const auto* p = rows[k] + (same_width ? 4 * (x + i) : xmap[x + i]);
          luma[x + i] = (77 * p[2] + 150 * p[1] + 29 * p[0] + 128) >> 8;
          r += p[2];
          g += p[1];
          blue += p[0];
        }
      }
      chroma[x] = byte(128 + ((-43 * r - 85 * g + 128 * blue + 512) >> 10));
      chroma[x + 1] = byte(128 + ((128 * r - 107 * g - 21 * blue + 512) >> 10));
    }
  }
}

template <bool vectorize>
inline void scale_bgra_420f_impl(const Props& s, const uint8_t* pixels, const Props& d, uint8_t* out) {
  scale_rows<vectorize>(s, pixels, d, out, 0, d.height);
}

inline void scale_bgra_420f(const Props& s, const uint8_t* pixels, const Props& d, uint8_t* out) {
  scale_bgra_420f_impl<true>(s, pixels, d, out);
}

}
