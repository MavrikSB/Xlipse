

#include <cstdint>
#include <dirent.h>
#include <signal.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "avc.h"
#include "battery.h"
#include "cpu_topo.h"
#include "darwin.h"
#include "fileport.h"
#include "sensors.h"
#include "gpu.h"
#include "hostlink.h"
#include "identity.h"
#include "isa_compat.h"
#include "torch.h"
#include "wifi.h"
#include "commpage.h"
#include "loader.h"
#include "log.h"
#include "path.h"
#include "signals.h"
#include "threads.h"
#include "ipc.h"
#include "iokit.h"
#include "shm.h"
#include "proc.h"
#include "iokit.h"
#include "iosurface.h"
#include "memobj.h"
#include "vm.h"

using namespace idroid;

namespace idroid {
char g_exe_path[1024];
bool g_ble_bridge = false;
}

namespace {

void usage() {
  fprintf(stderr,
          "usage: ikernel --root DIR [--android-bluetooth|--usb-bluetooth] [--ble-bridge] [--log trap,missing,load,vm,path] [-e KEY=VALUE]... "
          "[--phone-display WxH@SCALE] [--panel-port N] [--panel-socket PATH] [--audio-socket PATH] [--panel WxH[@PPI]] [--touch-rotate DEG] [--refresh HZ] [--serial SERIAL] [--gpu SOCKET | --gpu-record FILE] [--gpu-not PROGRAM]... [--gpu-only PROGRAM]... "
          "[--scratch DIR] [--pacga-trap] [--battery-socket PATH] [--torch-socket PATH] [--wifi-socket PATH] "
          "[--avc-decoder] [--hevc-decoder] "
          "/guest/program [args...]\n");
  exit(2);
}

uint32_t parse_log(const char* s) {
  uint32_t m = 0;
  struct { const char* n; Log l; } kNames[] = {
      {"trap", Log::kTrap}, {"missing", Log::kMissing}, {"load", Log::kLoad},
      {"vm", Log::kVm}, {"path", Log::kPath}, {"enter", Log::kEnter}, {"caller", Log::kCaller},
      {"frames", Log::kFrames}, {"bluetooth", Log::kBluetooth}};
  char buf[256];
  snprintf(buf, sizeof buf, "%s", s);
  for (char* tok = strtok(buf, ","); tok; tok = strtok(nullptr, ","))
    for (auto& n : kNames)
      if (strcmp(tok, n.n) == 0) m |= static_cast<uint32_t>(n.l);
  return m;
}

void host_rejects_syscall(int, siginfo_t* si, void*) {
  char line[96];
  int n = snprintf(line, sizeof line, "ikernel: the host's seccomp filter rejects system call %d\n", si->si_syscall);
  if (write(2, line, static_cast<size_t>(n)) < 0) {}
  _exit(126);
}

}

int main(int argc, char** argv) {
  {
    struct sigaction sa{};
    sa.sa_sigaction = host_rejects_syscall;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSYS, &sa, nullptr);
  }
  const char* root = nullptr;
  const char* display = nullptr;
  const char* gpu_record = nullptr;
  const char* gpu_host = nullptr;
  const char* scratch = nullptr;
  const char* battery_socket = nullptr;
  const char* torch_socket = nullptr;
  const char* wifi_socket = nullptr;
  int first_pid = -1;
  const char* envs[64];
  int nenv = 0;
  envs[nenv++] = "PATH=/var/jb/usr/bin:/var/jb/bin:/var/jb/usr/sbin:/var/jb/sbin:/usr/bin:/bin:/usr/sbin:/sbin";
  envs[nenv++] = "HOME=/var/root";
  envs[nenv++] = "TMPDIR=/tmp/";
  int i = 1;
  for (; i < argc && argv[i][0] == '-'; ++i) {
    if (!strcmp(argv[i], "--root") && i + 1 < argc) root = argv[++i];
    else if (!strcmp(argv[i], "--ble-bridge")) g_ble_bridge = true;
    else if (!strcmp(argv[i], "--android-bluetooth")) setenv("IDROID_BT_CONTROLLER", "panel", 1);
    else if (!strcmp(argv[i], "--usb-bluetooth")) setenv("IDROID_BT_CONTROLLER", "panel-usb", 1);
    else if (!strcmp(argv[i], "--avc-decoder")) avc::requested |= avc::kAvc;
    else if (!strcmp(argv[i], "--hevc-decoder")) avc::requested |= avc::kHevc;
    else if (!strcmp(argv[i], "--log") && i + 1 < argc) g_log_mask |= parse_log(argv[++i]);
    else if (!strcmp(argv[i], "-e") && i + 1 < argc && nenv < 62) envs[nenv++] = argv[++i];
    else if ((!strcmp(argv[i], "--guest-env") || !strcmp(argv[i], "--system-env")) && i + 1 < argc &&
             proc::g_nguest_env < 16) {
      proc::g_guest_env_all[proc::g_nguest_env] = argv[i][2] == 's';
      proc::g_guest_env[proc::g_nguest_env++] = argv[++i];
    }
    else if (!strcmp(argv[i], "--probe-after") && i + 1 < argc) g_probe_after = static_cast<uint32_t>(atoi(argv[++i]));
    else if (!strcmp(argv[i], "--poke") && i + 1 < argc) {
      char* end;
      uint64_t addr = strtoull(argv[++i], &end, 16);
      if (*end == '=') poke_add(addr, static_cast<uint32_t>(strtoul(end + 1, nullptr, 16)));
    }
    else if (!strcmp(argv[i], "--probe") && i + 1 < argc) {
      char* end;
      uint64_t addr = strtoull(argv[++i], &end, 16);
      int hits = 1, reg = -1;
      long long off = 0, off2 = INT64_MIN;
      if (*end == ':') hits = static_cast<int>(strtol(end + 1, &end, 10));
      if (*end == ':') reg = static_cast<int>(strtol(end + 1, &end, 10));
      if (*end == ':') off = strtoll(end + 1, &end, 16);
      if (*end == ':') off2 = strtoll(end + 1, &end, 16);
      probe_add(addr, hits, reg, off, off2);
    }
    else if (!strcmp(argv[i], "--pid") && i + 1 < argc) first_pid = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--pacga-trap")) isa_compat::set_pacga_stubs(false);
    else if (!strcmp(argv[i], "--phone-display") && i + 1 < argc) display = argv[++i];
    else if (!strcmp(argv[i], "--panel-port") && i + 1 < argc) hostlink::g_port = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--panel-socket") && i + 1 < argc) {
      const char* path = argv[++i];
      hostlink::g_panel_socket = *path ? path : nullptr;
    }
    else if (!strcmp(argv[i], "--audio-socket") && i + 1 < argc) {
      const char* path = argv[++i];
      hostlink::g_audio_socket = *path ? path : nullptr;
    }
    else if (!strcmp(argv[i], "--panel") && i + 1 < argc) {
      unsigned pw = 0, ph = 0, ppi = 0;
      const int n = sscanf(argv[++i], "%ux%u@%u", &pw, &ph, &ppi);
      if (n >= 2 && pw >= 320 && pw <= 4096 && ph >= 320 && ph <= 4096) {
        iokit::g_panel_width = pw;
        iokit::g_panel_height = ph;
        if (n == 3 && ppi >= 120 && ppi <= 1000) iokit::g_panel_ppi = ppi;
      }
    }
    else if (!strcmp(argv[i], "--battery-socket") && i + 1 < argc) battery_socket = argv[++i];
    else if (!strcmp(argv[i], "--touch-rotate") && i + 1 < argc) {
      const int deg = atoi(argv[++i]);
      if (deg == 0 || deg == 90 || deg == 180 || deg == 270) iokit::g_touch_rotate = deg;
    }
    else if (!strcmp(argv[i], "--torch-socket") && i + 1 < argc) torch_socket = argv[++i];
    else if (!strcmp(argv[i], "--wifi-socket") && i + 1 < argc) wifi_socket = argv[++i];
    else if (!strcmp(argv[i], "--serial") && i + 1 < argc) iokit::set_serial(argv[++i]);
    else if (!strcmp(argv[i], "--refresh") && i + 1 < argc) {
      const int hz = atoi(argv[++i]);
      static char beat[40];
      if (hz >= 10 && hz <= 240) {
        hostlink::g_refresh_hz = hz;
        snprintf(beat, sizeof beat, "CA_HEARTBEAT_RATE=%d", hz);
        proc::g_panel_env = beat;
      }
    }
    else if (!strcmp(argv[i], "--gpu-record") && i + 1 < argc) gpu_record = argv[++i];
    else if (!strcmp(argv[i], "--gpu") && i + 1 < argc) gpu_host = argv[++i];
    else if (!strcmp(argv[i], "--gpu-only") && i + 1 < argc) gpu::allow_only(argv[++i]);
    else if (!strcmp(argv[i], "--gpu-not") && i + 1 < argc) gpu::keep_from(argv[++i]);
    else if (!strcmp(argv[i], "--scratch") && i + 1 < argc) scratch = argv[++i];
    else if (!strcmp(argv[i], "--tweaks")) proc::set_tweaks_enabled(true);
    else if (!strcmp(argv[i], "--no-qos-nice")) threads::g_qos_nice = false;
    else if (!strcmp(argv[i], "--only") && i + 1 < argc) snprintf(g_log_only, sizeof g_log_only, "%s", argv[++i]);
    else usage();
  }
  if (!root || i >= argc) usage();
  envs[nenv] = nullptr;
  const char* program = argv[i];
  snprintf(g_exe_path, sizeof g_exe_path, "%s", program);

  rlimit was, files;
  bool have_limits = fileport::raise_open_files(was, files);
  log_init();
  if (!have_limits) logf("ikernel: cannot read open-file limit");
  else if (files.rlim_cur != was.rlim_cur || files.rlim_cur <= fileport::kPrivate)
    logf("ikernel: open files per process: %llu, was %llu%s",
         static_cast<unsigned long long>(files.rlim_cur), static_cast<unsigned long long>(was.rlim_cur),
         files.rlim_cur <= fileport::kPrivate ? ": too few for fileports" : "");
  threads::qos_nice_init();
  if (scratch) path::set_shm_parent(scratch);
  path::set_root(root);
  if (display) {
    if (!identity::configure_display(display)) usage();
    const auto& phone = identity::get();
    iokit::g_panel_width = phone.panel_width;
    iokit::g_panel_height = phone.panel_height;
    iokit::g_panel_ppi = phone.panel_ppi;
  }
  darwin::g_macos_ssv = identity::mac();
  {
    std::string d(root);
    size_t slash = d.find_last_of('/');
    if (slash != std::string::npos) d.resize(slash);
    hostlink::g_volume_socket = strdup((d + "/volume.sock").c_str());
  }
  if (identity::phone() && !scratch) {





    const auto& phone = identity::get();
    char mode[48];
    snprintf(mode, sizeof mode, "%ux%u@%u\n", phone.panel_width, phone.panel_height,
             identity::display_scale());
    std::string d(root);
    while (d.size() > 1 && d.back() == '/') d.pop_back();
    size_t slash = d.find_last_of('/');
    if (slash != std::string::npos) d.resize(slash ? slash : 1);
    else d = ".";
    const std::string marker = (d == "/" ? "" : d) + "/display-mode";
    char last[48] = {};
    if (FILE* f = fopen(marker.c_str(), "r")) {
      if (!fgets(last, sizeof last, f)) last[0] = 0;
      fclose(f);
    }
    if (strcmp(last, mode) != 0) {
      const std::string cache = std::string(root) +
          "/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.mobilegestaltcache"
          "/Library/Caches/com.apple.MobileGestalt.plist";
      if (unlink(cache.c_str()) == 0 || errno == ENOENT) {
        if (FILE* f = fopen(marker.c_str(), "w")) {
          fputs(mode, f);
          fclose(f);
        }
      }
    }
  }
  {
    const char* cmd = path::shm_dir();
    if (DIR* d = opendir(cmd)) {
      while (dirent* e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        char f[path::kMax + 300];
        snprintf(f, sizeof f, "%s/%s", cmd, e->d_name);
        unlink(f);
      }
      closedir(d);
    }
  }
  cpu_topo::init();
  shm::init();
  trap::init_status_lock();
  trap::init_ino_cache();
  iokit::init_panel_power();
  battery::init();
  sensors::init();
  wifi::init();
  if (wifi_socket) wifi::enable();
  iokit::init();
  if (battery_socket && hostlink::serve_battery(battery_socket)) {
    battery::enable();
    if (!battery::wait_for_report()) logf("ikernel: battery link: no initial reading");
  }
  if (wifi_socket && hostlink::serve_wifi(wifi_socket) && !wifi::wait_for_report())
    logf("ikernel: wifi link: no initial reading");
  torch::init();
  if (torch_socket) hostlink::serve_torch(torch_socket);
  if (first_pid < 0) first_pid = strcmp(program, "/sbin/launchd") == 0 ? 1 : 100;
  ipc::init(first_pid);
  proc::init_first(first_pid);
  fileport::init();
  memobj::init();
  iosurface::init();
  iokit::init_input();
  if (gpu_host ? !gpu::use_host(gpu_host) : gpu_record && !gpu::use_record(gpu_record)) exit(2);
  if (first_pid == 1) gpu::write_corevideo_alignment();
  vm::reserve_all();
  install_signal_handlers();
  install_seccomp();
  char* gargv[64];
  int gargc = 0;
  for (int k = i; k < argc && gargc < 63; ++k) gargv[gargc++] = argv[k];
  gargv[gargc] = nullptr;
  proc::exec_image(program, gargv, envs);
}
