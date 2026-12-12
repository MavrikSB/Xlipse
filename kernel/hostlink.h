// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstdint>

namespace idroid::hostlink {

inline constexpr int kDefaultPort = 27042;
extern int g_port;
extern int g_refresh_hz;

enum Sensor : int { kAccelerometer = 1, kGyro = 2, kMagnetometer = 3, kDeviceMotion = 4, kOrientation = 5 };
inline constexpr int kSensors = 5;

struct Input {
  enum Kind : uint32_t { kTouch, kKey, kDisconnected, kWheel, kSensor, kDeviceMotion } kind;
  int source;
  uint32_t a, b;
  float x, y, z;
  float motion[10];
  uint64_t time_ns;
};
using InputSink = void (*)(const Input&);

void start();
void set_input_sink(InputSink sink);

bool serve_battery(const char* path);
void battery_before_fork();
void battery_after_fork(bool child);

void power(bool on);

void sensor_interval(Sensor sensor, uint32_t us);

struct Picture {
  const uint8_t* pixels;
  uint32_t width, height;
  uint64_t bytes_per_row;
  bool rgba16f;
};
inline constexpr int kMaxFps = 30;
void set_scanout(bool (*lock)(Picture*), void (*unlock)());
void changed(bool shown_by_host = false);

inline constexpr char kAudioDevice[] = "/dev/idroid-audio";
int audio_open(bool cloexec);

inline constexpr char kVolumeDevice[] = "/dev/idroid-volume";
inline constexpr uint32_t kVolumeMagic = 0x4C564449;
extern const char* g_volume_socket;
int volume_open(bool cloexec);
void volume_before_fork();
void volume_after_fork(bool child);

}
