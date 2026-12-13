// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../kernel/display_scale.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>

static void compare_scale(unsigned width, unsigned height, unsigned output_width,
                          unsigned output_height, bool benchmark = false) {
  using namespace idroid::iosurface;
  Props s{}, d{};
  s.width = width;
  s.height = height;
  s.bytes_per_element = 4;
  s.bytes_per_row = 4 * width + 12;
  s.alloc_size = s.height * s.bytes_per_row;
  s.pixel_format = 0x42475241;
  d.pixel_format = 0x34323066;
  d.width = output_width;
  d.height = output_height;
  d.plane_count = 2;
  d.planes[0].offset = 7;
  d.planes[0].bytes_per_row = output_width + 3;
  d.planes[1].offset = 16 + d.height * (output_width + 3);
  d.planes[1].bytes_per_row = output_width + 5;
  d.alloc_size = d.planes[1].offset + (d.height / 2) * (output_width + 5);
  assert(can_scale(s, d));
  std::vector<uint8_t> src(s.alloc_size);
  std::vector<uint8_t> actual(d.alloc_size, 42), expected = actual;
  uint32_t seed = 1;
  for (unsigned j = 0; j < height; ++j) {
    for (unsigned x = 0; x < width; ++x) {
      auto* p = src.data() + j * s.bytes_per_row + 4 * x;
      for (unsigned k = 0; k < 4; ++k) {
        seed = seed * 1664525u + 1013904223u;
        p[k] = j < 2 ? ((x / 2) & (1u << k) ? 255 : 0) : seed >> 24;
      }
    }
  }
  scale_bgra_420f_impl<false>(s, src.data(), d, expected.data());
  scale_bgra_420f(s, src.data(), d, actual.data());
  assert(actual == expected);
  std::fill(actual.begin(), actual.end(), 42);
  for (uint32_t end = d.height; end;) {
    const uint32_t first = end > 48 ? end - 48 : 0;
    scale_rows<true>(s, src.data(), d, actual.data(), first, end);
    end = first;
  }
  assert(actual == expected);
  if (benchmark) {
    auto measure = [&](auto fn) {
      using namespace std::chrono;
      auto begin = steady_clock::now();
      for (int i = 0; i < 60; ++i) fn(s, src.data(), d, actual.data());
      return duration<double, std::milli>(steady_clock::now() - begin).count() / 60;
    };
    double scalar = measure(scale_bgra_420f_impl<false>);
    double optimized = measure(scale_bgra_420f);
    printf("%ux%u -> %ux%u scalar %.3f ms optimized %.3f ms\n", width, height,
           output_width, output_height, scalar, optimized);
  }
}

int main(int argc, char** argv) {
  for (unsigned width : {2, 14, 16, 18, 30, 32, 34, 1280})
    for (unsigned height : {17, 32, 61})
      for (unsigned input : {width, width / 2, width + 13, width - 1, 1u, 16u, 17u})
        compare_scale(input, height, width, 32);
  const bool benchmark = argc > 1 && !strcmp(argv[1], "--bench");
  compare_scale(1592, 896, 1920, 1080, benchmark);
  compare_scale(1920, 1080, 1920, 1080, benchmark);
  if (benchmark) {
    compare_scale(1280, 720, 1280, 720, true);
    compare_scale(1920, 1080, 1280, 720, true);
  }
  using namespace idroid::iosurface;
  Props s{}, d{};
  s.width = s.height = 4;
  s.bytes_per_element = 4;
  s.bytes_per_row = 20;
  s.alloc_size = 80;
  s.pixel_format = 0x42475241;
  d.pixel_format = 0x34323066;
  d.width = d.height = d.plane_count = 2;
  d.alloc_size = 16;
  d.planes[0].bytes_per_row = d.planes[1].bytes_per_row = 4;
  d.planes[1].offset = 12;
  assert(can_scale(s, d));
  uint8_t src[80]{}, dst[16];
  memset(dst, 42, sizeof dst);
  scale_bgra_420f(s, src, d, dst);
  assert(dst[0] == 0 && dst[12] == 128 && dst[13] == 128);
  for (int i : {24, 32, 64, 72}) src[i + 2] = 255;
  scale_bgra_420f(s, src, d, dst);
  assert(dst[0] == 77 && dst[1] == 77 && dst[4] == 77 && dst[5] == 77);
  assert(dst[12] == 85 && dst[13] == 255);
  assert(dst[2] == 42 && dst[10] == 42 && dst[14] == 42);
  d.planes[1].offset = 6;
  assert(!can_scale(s, d));
  d.planes[1].offset = 13;
  assert(!can_scale(s, d));
  d.planes[1].offset = 12;
  d.width = 3;
  assert(!can_scale(s, d));
  puts("display_scale ok");
}
