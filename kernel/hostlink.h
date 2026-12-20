




































































































































#pragma once
#include <cstddef>
#include <cstdint>

namespace idroid::hostlink {

inline constexpr int kDefaultPort = 27042;
extern int g_port;
extern const char* g_panel_socket;
extern const char* g_audio_socket;
extern int g_refresh_hz;


enum Sensor : int {
  kAccelerometer = 1,
  kGyro = 2,
  kMagnetometer = 3,
  kDeviceMotion = 4,
  kOrientation = 5,
  kAmbientLight = 6,
  kCompassMotion = 7,
};
inline constexpr int kSensors = 7;

inline constexpr unsigned kKeyboards = 8;
inline constexpr unsigned kMice = 8;
inline constexpr unsigned kGamepads = 4;
struct DeviceInfo {






  uint32_t vendor, product, flags;
  char uuid[40], name[128];
};
static_assert(sizeof(DeviceInfo) == 180);
extern DeviceInfo boot_keyboards[kKeyboards];
extern DeviceInfo boot_mice[kMice];
extern DeviceInfo boot_gamepads[kGamepads];
void keyboard_leds(unsigned slot, int source, uint32_t mask);

struct Input {
  enum Kind : uint32_t { kTouch, kTrackpad, kKey, kStylus, kDisconnected, kWheel, kSensor, kDeviceMotion, kGamepad, kMouse,
                         kMouseDevice, kKeyboard, kKeyboardKey, kGamepadDevice, kPadSensor, kPadTouch, kPointer,
                         kCompassMotion } kind;
  unsigned slot;
  const DeviceInfo* device;
  int source;
  uint32_t a, b;
  float x, y, z;
  float pressure;
  float altitude;
  float azimuth;
  float motion[18];
  uint64_t time_ns;
};
using InputSink = void (*)(const Input&);


void start();
void set_input_sink(InputSink sink);




bool serve_battery(const char* path);
void battery_before_fork();
void battery_after_fork(bool child);



bool serve_torch(const char* path);
void torch_before_fork();
void torch_after_fork(bool child);


bool serve_wifi(const char* path);
void serve_wifi_client(int fd);
void wifi_before_fork();
void wifi_after_fork(bool child);


struct TorchSession {
  int ls = -1;
  int wake = -1;
  uint32_t uid = 0;
  int32_t self_host_pid = 0;
  int client = -1;
  int owner_pidfd = -1;
  int32_t watched_pid = 0;
  bool allow_pidfd = true;
  uint8_t rec[16] = {};
  size_t have = 0;
  uint32_t sent_cmd_gen = 0;

  void clear_owner_watch();
  bool sync_owner_watch(uint32_t op, int32_t owner_pid);
  void drop_client();
  void send_desired();
  bool handle_poll(short ls_revents, short wake_revents, short client_revents, short owner_revents,
                   int polled_client, int polled_owner_pidfd, int32_t polled_owner_pid);
  void shutdown();
};



void init();


void power(bool on);



void init_brightness();
void brightness(uint32_t slider);


void sensor_interval(Sensor sensor, uint32_t us);


bool sensor_interval_of(Sensor sensor, uint32_t* out_us);
void gamepad_owner(unsigned slot, int source, uint32_t generation = 0);
void gamepad_color(unsigned slot, uint32_t rgb);
void gamepad_motion(unsigned slot, bool enabled);

void player_light(unsigned slot, uint32_t mask, uint32_t value);


void gamepad_motor(unsigned slot, uint32_t report);





struct Picture {
  const uint8_t* pixels;
  uint32_t width, height;
  uint64_t bytes_per_row;
  bool rgba16f;
};
inline constexpr int kMaxFps = 60;




struct ScanPacer {
  uint64_t next_scan_us = 0;

  uint64_t wait_us(uint64_t now_us, int cap_fps) {
    if (!next_scan_us || cap_fps <= 0) return 0;
    const uint64_t period = 1000000ULL / static_cast<uint64_t>(cap_fps);
    const uint64_t early = period / 10;
    const uint64_t max_deadline = now_us + period + early;
    if (next_scan_us > max_deadline) next_scan_us = now_us + period;
    const uint64_t earliest = next_scan_us > early ? next_scan_us - early : 0;
    return now_us < earliest ? earliest - now_us : 0;
  }

  void note_scan(uint64_t now_us, int cap_fps) {
    if (cap_fps <= 0) return;
    const uint64_t period = 1000000ULL / static_cast<uint64_t>(cap_fps);
    const uint64_t early = period / 10;
    if (!next_scan_us || now_us > next_scan_us + early || next_scan_us > now_us + period + early)
      next_scan_us = now_us + period;
    else
      next_scan_us += period;
  }
};
void set_scanout(bool (*lock)(Picture*), void (*unlock)());


void changed(bool shown_by_host = false);
void cursor_image(uint32_t width, uint32_t height, const uint8_t* rgba);
void color_matrix(const float m[9]);
void cursor_pos(int32_t x, int32_t y, uint32_t w, uint32_t h, uint32_t panel_w, uint32_t panel_h,
                bool visible);



inline constexpr char kAudioDevice[] = "/dev/idroid-audio";
int audio_open(bool cloexec);




inline constexpr char kVolumeDevice[] = "/dev/idroid-volume";
inline constexpr uint32_t kVolumeMagic = 0x4C564449;




inline constexpr uint32_t kVolumeReplayMagic = 0x52564449;
extern const char* g_volume_socket;
int volume_open(bool cloexec);
void volume_before_fork();
void volume_after_fork(bool child);

}
