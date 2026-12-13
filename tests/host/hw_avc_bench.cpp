// SPDX-License-Identifier: GPL-3.0-or-later
#include "hw_avc.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <thread>

using Clock = std::chrono::steady_clock;
constexpr int width = 1920, height = 1080, pitch = width + 64, frames = 360;

static void render(uint8_t* y, uint8_t* uv, int frame) {
  for (int i = 0; i < height; ++i) {
    int row = (i + frame * 9) % 144;
    auto* dst = y + i * pitch;
    for (int k = 0; k < width; k += 240) {
      memset(dst + k, row < 8 ? 32 : 58 + k / 16, 240);
      if (row >= 24 && row < 116 && row % 25 < 14) {
        for (int j = 16; j < 205; j += 24)
          memset(dst + k + j, 224, 8 + (j * 7 + k + row / 25) % 14);
      }
    }
    memset(dst + (frame * 7) % (width - 96), 245, 96);
    if (i & 1) continue;
    for (int x = 0; x < width; x += 2) {
      uv[i / 2 * pitch + x] = 85 + x / 48;
      uv[i / 2 * pitch + x + 1] = 75 + row / 3;
    }
  }
}

int main(int argc, char** argv) {
  void* binder = dlopen("libbinder_ndk.so", RTLD_NOW);
  if (binder) {
    auto startPool = reinterpret_cast<void (*)()>(dlsym(binder, "ABinderProcess_startThreadPool"));
    if (startPool) startPool();
  }
  HwAvc codec;
  const bool paced = argc > 2 && !strcmp(argv[2], "paced");
  if (!codec.open(width, height, 60, 0, argc > 3 ? argv[3] : nullptr)) return 1;
  printf("component=%s %dx%d paced=%d\n", codec.name(), width, height, paced);
  std::vector<uint8_t> image(pitch * height * 3 / 2, 0xcc), output;
  uint8_t* y = image.data();
  uint8_t* uv = y + pitch * height;
  FILE* file = argc > 1 ? fopen(argv[1], "wb") : nullptr;
  if (argc > 1 && !file) return 2;
  std::vector<double> samples;
  int slow = 0, late = 0;
  auto start = Clock::now();
  for (int i = 0; i < frames; ++i) {
    const auto pts = int64_t(i) * 1000000 / 60;
    if (paced) std::this_thread::sleep_until(start + std::chrono::microseconds(pts));
    render(y, uv, i);
    auto before = Clock::now();
    if (!codec.encode(y, pitch, uv, pitch, pts, i % 90 == 0, output, i ? 80 : 500)) {
      fprintf(stderr, "failed at frame %d\n", i);
      return 3;
    }
    auto after = Clock::now();
    double ms = std::chrono::duration<double, std::milli>(after - before).count();
    if (!i) printf("first %.3f ms\n", ms);
    else {
      samples.push_back(ms);
      if (ms > 1000.0 / 60) ++slow;
      if (after > start + std::chrono::microseconds(pts + 16667)) ++late;
    }
    if (file && fwrite(output.data(), 1, output.size(), file) != output.size()) return 4;
  }
  double seconds = std::chrono::duration<double>(Clock::now() - start).count();
  if (file && fclose(file)) return 5;
  std::sort(samples.begin(), samples.end());
  printf("%d frames in %.3f s (%.2f fps), steady encode ms p50=%.3f p95=%.3f p99=%.3f max=%.3f "
         "over16.67=%d late=%d\n", frames, seconds, frames / seconds,
         samples[samples.size()/2], samples[samples.size()*95/100], samples[samples.size()*99/100],
         samples.back(), slow, late);
  return 0;
}
