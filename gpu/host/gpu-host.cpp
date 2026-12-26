// SPDX-License-Identifier: GPL-3.0-or-later

#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <sched.h>
#include <sys/resource.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <unwind.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <ctime>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "reims_graphics_wire.h"
#include "reims_vgpu.h"

#include "RgfxContextSlots.hpp"
#include "RgfxDeferredAnswers.hpp"
#include "RgfxFeatures.hpp"
#include "RgfxIdChunks.hpp"
#include "RgfxQueuePublish.hpp"
#include "RgfxRegionSpans.hpp"
#include "RgfxSharedEventPorts.hpp"
#include "RgfxSharedPipelines.hpp"
#include "RgfxSubmitGate.hpp"
#include "RgfxUserClientABI.hpp"

#include "gpu_link.h"
#include "mem_warm.hpp"

#include "control_wait.hpp"
#include "display_events.hpp"
#include "display_out.hpp"
#include "frame_hint.hpp"
#include "frame_trace.hpp"
#include "gpu_perf.hpp"
#include "peer_watch.hpp"
#include "surface_writes.hpp"
#include "queue_waiters.hpp"

namespace threads {
const int kSignal = SIGRTMIN + 7;
std::atomic<int> g_pending{0};

struct Frames { uintptr_t pc[48]; int n; };
_Unwind_Reason_Code step(struct _Unwind_Context* c, void* arg) {
  auto* f = static_cast<Frames*>(arg);
  if (f->n >= 48) return _URC_END_OF_STACK;
  f->pc[f->n++] = _Unwind_GetIP(c);
  return _URC_NO_REASON;
}

void on_signal(int) {
  int saved = errno;
  Frames f{};
  _Unwind_Backtrace(step, &f);
  char line[8192];
  char name[32] = "?";
  int fd = open("/proc/thread-self/comm", O_RDONLY | O_CLOEXEC);
  if (fd >= 0) {
    ssize_t n = read(fd, name, sizeof name - 1);
    if (n > 0) {
      name[n] = 0;
      if (name[n - 1] == '\n') name[n - 1] = 0;
    }
    close(fd);
  }
  int at = snprintf(line, sizeof line, "gpu-host: thread %d (%s):\n", static_cast<int>(syscall(SYS_gettid)), name);
  if (at < 0) at = 0;
  else if (at >= static_cast<int>(sizeof line)) at = static_cast<int>(sizeof line) - 1;
  for (int i = 2; i < f.n && at < static_cast<int>(sizeof line) - 200; ++i) {
    Dl_info info{};
    int wrote = 0;
    if (dladdr(reinterpret_cast<void*>(f.pc[i]), &info) && info.dli_fname) {
      const char* base = strrchr(info.dli_fname, '/');
      wrote = snprintf(line + at, sizeof line - at, "  %s+%#lx %s\n", base ? base + 1 : info.dli_fname,
                       static_cast<unsigned long>(f.pc[i] - reinterpret_cast<uintptr_t>(info.dli_fbase)),
                       info.dli_sname ? info.dli_sname : "");
    } else {
      wrote = snprintf(line + at, sizeof line - at, "  %#lx\n", static_cast<unsigned long>(f.pc[i]));
    }
    if (wrote > 0) {
      const int cap = static_cast<int>(sizeof line) - 1;
      at = (wrote >= cap - at) ? cap : at + wrote;
    }
  }
  (void)!write(2, line, at);
  g_pending.store(0);
  errno = saved;
}

void dump_all() {
  DIR* d = opendir("/proc/self/task");
  if (!d) return;
  int self = static_cast<int>(syscall(SYS_gettid));
  while (dirent* e = readdir(d)) {
    int tid = atoi(e->d_name);
    if (tid <= 0 || tid == self) continue;
    g_pending.store(1);
    if (syscall(SYS_tgkill, getpid(), tid, kSignal) != 0) continue;
    for (int i = 0; i < 500 && g_pending.load(); ++i) usleep(1000);
  }
  closedir(d);
}

void install() {
  struct sigaction sa {};
  sa.sa_handler = on_signal;
  sa.sa_flags = SA_RESTART;
  sigaction(kSignal, &sa, nullptr);
}
}

namespace {

using namespace idroid;

constexpr int32_t kIOReturnSuccess = 0;
constexpr int32_t kIOReturnInternalError = static_cast<int32_t>(0xE00002BC);
constexpr int32_t kIOReturnNoMemory = static_cast<int32_t>(0xE00002BD);
constexpr int32_t kIOReturnNoResources = static_cast<int32_t>(0xE00002BE);
constexpr int32_t kIOReturnBadArgument = static_cast<int32_t>(0xE00002C2);
constexpr int32_t kIOReturnExclusiveAccess = static_cast<int32_t>(0xE00002C5);
constexpr int32_t kIOReturnUnsupported = static_cast<int32_t>(0xE00002C7);
constexpr int32_t kIOReturnNotOpen = static_cast<int32_t>(0xE00002CD);
constexpr int32_t kIOReturnTimeout = static_cast<int32_t>(0xE00002D6);
constexpr int32_t kIOReturnNotReady = static_cast<int32_t>(0xE00002D8);
constexpr int32_t kIOReturnAborted = static_cast<int32_t>(0xE00002EB);

constexpr uint64_t kPage = 0x4000;
constexpr uint32_t kLifecycleMessageMax = RGFX_CONTROL_RING_DATA_SIZE / 2;
constexpr uint32_t kLifecycleReplyMax = 128;
constexpr uint32_t kContextNumberLimit = uint32_t{1} << (64 - RGFX_CONTEXT_OBJ_ID_SHIFT);
constexpr uint64_t kDisplayBlock = 0x10000;
constexpr uint64_t kSurfaceRamBase = 0x100000000ull;
constexpr uint64_t kSurfaceSpan = kPage;
constexpr uint64_t kSurfaceRunsFrom = kSurfaceSpan + RGFX_SURFACE_HOLD_ROOM;
constexpr uint64_t kSurfaceTotal = kSurfaceRunsFrom + 0x1000;
constexpr uint64_t kSurfaceTaken = (kSurfaceTotal + kPage - 1) & ~(kPage - 1);
constexpr uint64_t kSurfaceClientsAt = 12, kSurfaceGenAt = 16;
constexpr uint32_t kDisplayRing = 0x4000;
struct Record {
  uint32_t magic;
  uint32_t wire_version;
  uint64_t region_size;
  uint64_t features;
  uint64_t taken;
  uint32_t features_ext;
  uint32_t device_info_size;
  uint32_t video_caps_size;
  uint32_t reserved;
};
constexpr uint32_t kRecordMagic = 0x56444749;

bool g_verbose = false;
bool g_trace_frames = false;
bool g_trace = false;
bool g_trace_draws = false;
bool g_trace_pipelines = false;
bool g_batch = true;
bool g_frame_hint = true;
bool g_guest_work_hint = true;

std::string format_log(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  char line[512];
  va_list again;
  va_copy(again, ap);
  const int n = vsnprintf(line, sizeof line, fmt, ap);
  va_end(ap);
  std::string out;
  if (n >= static_cast<int>(sizeof line)) {
    out.resize(static_cast<size_t>(n) + 1);
    vsnprintf(&out[0], out.size(), fmt, again);
    out.pop_back();
  } else if (n > 0) {
    out.assign(line, static_cast<size_t>(n));
  }
  va_end(again);
  return out;
}

void say(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  char line[512];
  va_list again;
  va_copy(again, ap);
  const int n = vsnprintf(line, sizeof line, fmt, ap);
  va_end(ap);
  if (n >= static_cast<int>(sizeof line)) {
    std::string all(static_cast<size_t>(n) + 1, 0);
    vsnprintf(&all[0], all.size(), fmt, again);
    fprintf(stderr, "gpu-host: %s\n", all.c_str());
  } else {
    fprintf(stderr, "gpu-host: %s\n", line);
  }
  va_end(again);
}
#define VERBOSE(...) \
  do { \
    if (g_verbose) say(__VA_ARGS__); \
  } while (0)

uint64_t load64(volatile uint8_t* p) {
  return __atomic_load_n(reinterpret_cast<volatile uint64_t*>(p), __ATOMIC_SEQ_CST);
}
uint32_t load32(volatile uint8_t* p) {
  return __atomic_load_n(reinterpret_cast<volatile uint32_t*>(p), __ATOMIC_SEQ_CST);
}
void store64(volatile uint8_t* p, uint64_t v) {
  __atomic_store_n(reinterpret_cast<volatile uint64_t*>(p), v, __ATOMIC_SEQ_CST);
}
void store32(volatile uint8_t* p, uint32_t v) {
  __atomic_store_n(reinterpret_cast<volatile uint32_t*>(p), v, __ATOMIC_SEQ_CST);
}

static uint64_t record_now_ns() {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<uint64_t>(ts.tv_sec) * 1000000000ull + static_cast<uint64_t>(ts.tv_nsec);
}

constexpr uint64_t kProducer = offsetof(RgfxRingHeader, producer);
constexpr uint64_t kConsumer = offsetof(RgfxRingHeader, consumer);
constexpr uint64_t kConsumerIdle = offsetof(RgfxRingHeader, consumer_idle);
constexpr uint64_t kArmed = offsetof(RgfxRingHeader, armed);

struct ControlMessage {
  const uint8_t* data;
  size_t size;
};

template <typename T>
ControlMessage bytes_of(const T& message) {
  static_assert(sizeof(T) >= sizeof(RgfxMsgHeader));
  return {reinterpret_cast<const uint8_t*>(&message), sizeof(T)};
}

bool peer_gone(int fd) {
  pollfd p = {fd, POLLIN, 0};
  if (poll(&p, 1, 0) <= 0) return false;
  char c;
  ssize_t n = recv(fd, &c, 1, MSG_PEEK | MSG_DONTWAIT);
  return n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR);
}

struct Queue {
  RgfxQueueCreate create;
  uint64_t last_producer = 0;
  uint64_t completed = 0;
  uint64_t posted_seen = 0;
};

struct SurfaceBlock {
  uint32_t surface = 0;
  uint64_t offset = 0;
  uint64_t size = 0;
  uint64_t serial = 0;
  uint64_t ram_offset = 0, length = 0;
  std::map<uint64_t, int> holds;
  bool making = true;
  bool releasing = false;
  uint64_t cpu_gen = 0;
  bool syncing = false;
  int warm_pins = 0;
  bool written = false;
  SurfaceWrites::List writes;
};


struct Client {
  uint64_t id = 0;
  uint64_t key = 0;
  std::string name;
  int connections = 0;
  int calls = 0;
  std::atomic<bool> closed{false};
  bool drained = false;
  bool has_context = false;
  uint32_t context = 0;
  uint32_t first_unit = 0, units = 0;
  std::map<uint64_t, uint64_t> blocks;
  uint64_t block_misses = 0, last_miss_log_ns = 0;
  std::vector<Queue> queues;
  uint64_t creating_queue = 0;
  uint64_t wakes = 0;
  std::condition_variable wakes_changed;
  uint64_t gpu_buffers = 0, gpu_ns = 0, gpu_longest_ns = 0, gpu_first_ns = 0;
  uint64_t lat_ms[256] = {};
  uint64_t lat_count = 0, lat_sum_ms = 0, lat_max_ms = 0, lat_run_ns = 0, lat_first_ns = 0;
  std::map<uint64_t, std::pair<uint64_t, uint64_t>> calls_noted;
  std::map<uint32_t, uint64_t> submits_noted;
  uint64_t refusal_cache_hits = 0;
  std::chrono::steady_clock::time_point calls_since;
  uint64_t posted_buffers = 0, posted_bytes = 0, passes = 0, computes = 0, blits = 0, draws = 0, dispatches = 0;
};

constexpr int kPresentDrawnMs = 50;
constexpr int kPresentDrawnPanVkMs = 250;

class Host {
 public:
  int placement_fd() const { return placement_fd_; }
  void refresh_placement() {
    uint64_t requests;
    if (read(placement_fd_, &requests, sizeof requests) == sizeof requests) apply_placement();
  }
  void apply_placement() {
    perf_.apply_placement(g_frame_hint && placement_fd_ >= 0 ? &frame_hint_ : nullptr);
  }
  void set_present_drawn_ms(int ms) { present_drawn_ms_ = ms; }

  bool start(DisplayOut* display, uint64_t surface_ram_bytes) {
    display_out_ = display;
    if (display_out_) {
      display_out_->set_release_callback(
          [](void* ctx, uint64_t name, uint64_t value) {
            static_cast<Host*>(ctx)->display_signal(name, value);
          },
          this,
          [](void* ctx, uint64_t name) {
            return static_cast<Host*>(ctx)->display_event_admit(name);
          });
      display_out_->set_showing_callback(
          [](void* ctx, bool showing) {
            static_cast<Host*>(ctx)->warm_.on_visibility(showing);
          },
          this);
    }
    RvgMemoryRange ram_range = {};
    RvgMemoryMap ram_map = {&ram_range, 1};
    if (surface_ram_bytes) {
      ram_fd_ = static_cast<int>(syscall(SYS_memfd_create, "idroid-surfaces", MFD_CLOEXEC));
      void* at = MAP_FAILED;
      if (ram_fd_ >= 0 && ftruncate(ram_fd_, static_cast<off_t>(surface_ram_bytes)) == 0)
        at = mmap(nullptr, surface_ram_bytes, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_NORESERVE, ram_fd_, 0);
      if (at == MAP_FAILED) {
        say("no surface RAM of %llu MiB (%s): surfaces are copied", (unsigned long long)(surface_ram_bytes >> 20),
            strerror(errno));
        if (ram_fd_ >= 0) close(ram_fd_);
        ram_fd_ = -1;
      } else {
        ram_base_ = at;
        ram_size_ = surface_ram_bytes;
        ram_range.physical_address = kSurfaceRamBase;
        ram_range.physical_length = surface_ram_bytes;
        ram_range.host_address = at;
      }
    }
    RvgGraphicsCallbacks cb = {};
    cb.struct_size = sizeof cb;
    cb.ctx = this;
    cb.raise_interrupt = &Host::raise;
    RvgGraphicsDeviceConfig config = {};
    config.struct_size = sizeof config;
    config.callbacks = &cb;
    config.guest_arch = RVG_GUEST_ARCH_ARM64;
    RvgWindowConfig window = {};
    window.struct_size = sizeof window;
    if (display) {
      window.mode_width = static_cast<uint16_t>(display->width());
      window.mode_height = static_cast<uint16_t>(display->height());
      rvg_android_set_native_window(display->window());
      config.window = &window;
    }
    if (ram_size_) config.memory_map = &ram_map;
    RvgStatus status = rvg_graphics_device_create(&config, &device_);
    if (status != RVG_OK || !device_) {
      say("no graphics device (status %u)", status);
      return false;
    }
    region_ = static_cast<volatile uint8_t*>(rvg_graphics_device_region(device_, &size_));
    if (read_reg(RGFX_REG_MAGIC) != RGFX_MAGIC || read_reg(RGFX_REG_VERSION) != RGFX_VERSION) {
      say("not the device, or not wire version %u", RGFX_VERSION);
      return false;
    }
    uint64_t size = (static_cast<uint64_t>(read_reg(RGFX_REG_REGION_SIZE_HI)) << 32) |
                    read_reg(RGFX_REG_REGION_SIZE_LO);
    if (!region_ || size != size_ || size_ <= RGFX_CONTEXT_ALLOCATIONS_OFFSET + RGFX_CURSOR_SPAN) {
      say("a region of %llu bytes, the register says %llu", (unsigned long long)size_,
          (unsigned long long)size);
      return false;
    }
    features_ = (static_cast<uint64_t>(read_reg(RGFX_REG_FEATURES_HI)) << 32) |
                read_reg(RGFX_REG_FEATURES_LO);
    features_ext_ = read_reg(RGFX_REG_FEATURES_EXT);
    if (read_reg(RGFX_REG_STATUS) != RGFX_STATUS_RESET)
      write_reg(RGFX_REG_STATUS, RGFX_STATUS_RESET);
    surfaces_in_place_ = ram_size_ != 0 && (features_ & RGFX_FEATURE_SURFACE_PAGES) &&
                         (features_ & RGFX_FEATURE_SURFACE_CACHE);
    uint32_t carried = RGFX_FEATURE_SHARED_EVENT_NAMES | RGFX_FEATURE_COMMIT_ORDER;
    if (surfaces_in_place_) carried |= RGFX_FEATURE_SURFACE_ORDER;
    write_reg(RGFX_REG_DRIVER_FEATURES_LO, static_cast<uint32_t>(features_) & carried);
    constexpr uint64_t kCarriedHi = RGFX_FEATURE_PIPELINE_KEYS | RGFX_FEATURE_PIPELINE_ANSWERS;
    write_reg(RGFX_REG_DRIVER_FEATURES_HI, static_cast<uint32_t>((features_ & kCarriedHi) >> 32));
    produced_ = load64(ring0_submit() + kProducer);
    consumed_ = load64(ring0_complete() + kConsumer);
    write_reg(RGFX_REG_STATUS, RGFX_STATUS_DRIVER_READY);
    if (read_reg(RGFX_REG_STATUS) != RGFX_STATUS_DRIVER_READY) {
      say("the device did not take DRIVER_READY");
      return false;
    }
    taken_ = (static_cast<uint64_t>(read_reg(RGFX_REG_DRIVER_FEATURES_HI)) << 32) |
             read_reg(RGFX_REG_DRIVER_FEATURES_LO);
    if (taken_ & RGFX_FEATURE_PIPELINE_KEYS)
      shared_pipelines_ = std::make_unique<SharedPipelines>();
    arm_control();
    region_fd_ = find_region_file();
    if (region_fd_ < 0) {
      say("the region's file is not among this process's");
      return false;
    }
    const uint64_t end = (size_ - RGFX_CURSOR_SPAN) & ~(kPage - 1);
    free_[RGFX_CONTEXT_ALLOCATIONS_OFFSET] = end - RGFX_CONTEXT_ALLOCATIONS_OFFSET;
    perf_.init();
    peers_.start([this](uint64_t watch_id) { on_peer_gone(watch_id); });
    service_ = std::thread([this] { service_loop(); });
    if (surfaces_in_place_) block_worker_ = std::thread([this] { release_loop(); });
    if (shared_pipelines_ && (taken_ & RGFX_FEATURE_PIPELINE_ANSWERS))
      seed_shared_pipelines();
    RgfxDeviceInfo info;
    memcpy(&info, const_cast<uint8_t*>(region_) + RGFX_DEVICE_INFO_OFFSET, sizeof info);
    context_units_ = rgfxContextUnitsFor(
        info.version == RGFX_DEVICE_INFO_VERSION ? info.sizes[RGFX_DEVICE_INFO_MAX_BUFFER_LENGTH] : 0);
    say("wire %u, region %llu MiB, features 0x%llx ext 0x%x, taken 0x%llx, device info "
        "version %u",
        RGFX_VERSION, (unsigned long long)(size_ >> 20), (unsigned long long)features_,
        features_ext_, (unsigned long long)taken_, info.version);
    say("surfaces: %s (surface RAM %llu MiB, linear textures' rows aligned to %u bytes)",
        surfaces_in_place_ ? "in place, cached" : "copied", (unsigned long long)(ram_size_ >> 20),
        info.version == RGFX_DEVICE_INFO_VERSION ? info.min_linear_alignment_bgra8 : 0);
    apply_placement();
    MemWarm::SurfaceProvider surface_provider{};
    surface_provider.ctx = this;
    surface_provider.snapshot = [](void* ctx, int* fd, uint64_t* base, uint64_t* size,
                                   std::vector<idroid::swap_warm::MemfdRange>* out) {
      return static_cast<Host*>(ctx)->snapshot_live_surfaces(fd, base, size, out);
    };
    surface_provider.pin = [](const idroid::swap_warm::MemfdRange& r, void* ctx) {
      return static_cast<Host*>(ctx)->pin_surface_for_warm(r.id, r.serial);
    };
    surface_provider.unpin = [](const idroid::swap_warm::MemfdRange& r, void* ctx) {
      static_cast<Host*>(ctx)->unpin_surface_for_warm(r.id, r.serial);
    };
    warm_.set_surface_provider(surface_provider);
    warm_.start();
    warm_.trigger_start();
    return true;
  }

  struct SwapTimes {
    double since = 0, wait = 0, copy = 0, release = 0;
    unsigned count = 0;

    void note(double start, double ready, double copied, double end) {
      if (!count) since = start;
      wait += ready - start;
      copy += copied - ready;
      release += end - copied;
      if (++count < 2 || end - since < 1000) return;
      say("swaps: %u frames, mean wait %.2f ms, copy %.2f ms, release %.2f ms",
          count, wait / count, copy / count, release / count);
      *this = {};
    }
  };

  void boost_client_thread(const char* name) {
    perf_.place_thread(static_cast<int32_t>(syscall(SYS_gettid)), name);
  }

  void serve(int fd) {
    bool display = false;
    SwapTimes swaps;
    Client* client = nullptr;
    auto peer = peers_.add(fd);
    std::vector<uint8_t> packet(sizeof(gpulink::Request) + gpulink::kStructMax);
    std::vector<uint8_t> struct_out;
    for (;;) {
      ssize_t n;
      do n = recv(fd, packet.data(), packet.size(), 0);
      while (n < 0 && errno == EINTR);
      if (n <= 0) break;
      gpulink::Request rq;
      if (static_cast<size_t>(n) < sizeof rq) break;
      memcpy(&rq, packet.data(), sizeof rq);
      if (rq.magic != gpulink::kMagic || rq.scalars_in > gpulink::kScalars ||
          rq.scalars_out > gpulink::kScalars ||
          sizeof rq + rq.struct_in_size != static_cast<size_t>(n))
        break;
      gpulink::Reply rp = {};
      struct_out.clear();
      int pass_fd = -1;
      switch (rq.op) {
        case gpulink::kHello: {
          Record r = {};
          r.magic = kRecordMagic;
          r.wire_version = RGFX_VERSION;
          r.region_size = size_;
          r.features = features_;
          r.taken = taken_;
          r.features_ext = features_ext_;
          r.device_info_size = sizeof(RgfxDeviceInfo);
          r.video_caps_size = sizeof(RgfxVideoCaps);
          struct_out.resize(sizeof r + r.device_info_size + r.video_caps_size);
          memcpy(struct_out.data(), &r, sizeof r);
          memcpy(struct_out.data() + sizeof r, const_cast<uint8_t*>(region_) + RGFX_DEVICE_INFO_OFFSET,
                 r.device_info_size + r.video_caps_size);
          break;
        }
        case gpulink::kOpen:
          if (client) {
            rp.result = kIOReturnBadArgument;
            break;
          }
          client = new_client(fd);
          if (peer && client) {
            std::lock_guard<std::mutex> hold(lock_);
            conn_clients_[peer->id] = client;
          }
          rp.client = client->id;
          rp.key = client->key;
          pass_fd = region_fd_;
          break;
        case gpulink::kAttach:
          if (client || !(client = attach(rq.client, rq.key))) {
            rp.result = kIOReturnNotOpen;
          } else if (peer) {
            std::lock_guard<std::mutex> hold(lock_);
            conn_clients_[peer->id] = client;
          }
          break;
        case gpulink::kEventPort: {
          std::lock_guard<std::mutex> hold(lock_);
          if (!(taken_ & RGFX_FEATURE_SHARED_EVENT_NAMES)) {
            rp.result = kIOReturnUnsupported;
            break;
          }
          rp.scalars_out = 1;
          rp.out[0] = ++event_names_;
          events_[rp.out[0]] = EventPort{};
          break;
        }
        case gpulink::kEventUnname:
          event_unname(rq.in[0]);
          break;
        case gpulink::kEventWait:
          rp.scalars_out = 1;
          rp.result = display_wait(fd, peer.get(), rq.in[0], rq.in[1], rq.in[2], &rp.out[0]);
          break;
        case gpulink::kEventSignal:
          rp.result = display_signal(rq.in[0], rq.in[1]);
          break;
        case gpulink::kSwap: {
          if ((rq.scalars_in != 8 && rq.scalars_in != 10) || !rq.in[0] || rq.in[0] > UINT32_MAX ||
              rq.in[5] > UINT32_MAX || (rq.scalars_in == 10 && rq.in[8] > UINT32_MAX)) {
            rp.result = kIOReturnBadArgument;
            break;
          }
          if (!display) {
            display = true;
            pthread_setname_np(pthread_self(), "display-link-rx");
            perf_.boost_tid(static_cast<int32_t>(syscall(SYS_gettid)), -8, true);
          }
          uint64_t now = 0;
          const double start = g_verbose ? trace_now_ms() : 0;
          double ready = 0, copied_at = 0;
          std::optional<FrameTrace> frame;
          if (g_trace_frames)
            frame.emplace(say, record_now_ns, "swap", static_cast<uint32_t>(rq.in[0]), rq.in[1],
                          rq.in[3], rq.in[4], rq.in[6], rq.in[7]);
          rp.scalars_out = 1;
          bool unwaited = false;
          const auto epoch = hide_epoch_.load(std::memory_order_relaxed);
          auto result = gpulink::run_swap(
              [&] {
                if (frame) frame->mark(FrameTrace::Ready);
                return true;
              },
              [&](uint64_t* copied) {
                if (g_verbose) ready = trace_now_ms();
                RgfxPresentSurfaceWait signal = {};
                signal.event_obj_id = display_event(rq.in[3]);
                signal.value = rq.in[4];
                signal.timeout_ms = static_cast<uint32_t>(rq.in[5]);
                const bool ok = present(static_cast<uint32_t>(rq.in[0]), copied, rq.in[1], rq.in[2], epoch,
                                        rq.scalars_in == 10 ? static_cast<uint32_t>(rq.in[8]) : 0,
                                        rq.scalars_in == 10 ? rq.in[9] : 0,
                                        frame ? &*frame : nullptr,
                                        static_cast<int>(std::min<uint64_t>(rq.in[5], kSwapWaitMaxMs)),
                                        signal.event_obj_id ? &signal : nullptr) == kIOReturnSuccess;
                if (!ok)
                  unwaited = display_wait(fd, peer.get(), rq.in[3], rq.in[4], rq.in[5], &now) != kIOReturnSuccess;
                if (frame) frame->mark(FrameTrace::Returned);
                return ok;
              },
              [&] {
                if (g_verbose) copied_at = trace_now_ms();
                if (display_out_ && display_event_ready(rq.in[6]) &&
                    display_out_->defer_release(rq.in[2], rq.in[6], rq.in[7]))
                  return true;
                return display_signal(rq.in[6], rq.in[7]) == kIOReturnSuccess;
              });
          if (result == gpulink::SwapResult::Panel && unwaited) result = gpulink::SwapResult::WaitFailed;
          rp.out[0] = static_cast<uint64_t>(result);
          const double end = g_verbose && result == gpulink::SwapResult::Released ? trace_now_ms() : 0;
          if (frame) frame->finish(static_cast<uint64_t>(result));
          if (g_verbose && result == gpulink::SwapResult::Released)
            swaps.note(start, ready, copied_at, end);
          break;
        }
        case gpulink::kPresent: {
          std::optional<FrameTrace> frame;
          if (g_trace_frames) {
            frame.emplace(say, record_now_ns, "present", static_cast<uint32_t>(rq.in[0]),
                          rq.scalars_in > 1 ? rq.in[1] : 0);
            frame->mark(FrameTrace::Ready);
          }
          rp.scalars_out = 1;
          rp.result = present(static_cast<uint32_t>(rq.in[0]), &rp.out[0], rq.scalars_in > 1 ? rq.in[1] : 0,
                              rq.scalars_in > 2 ? rq.in[2] : 0, hide_epoch_.load(std::memory_order_relaxed),
                              rq.scalars_in > 3 ? static_cast<uint32_t>(rq.in[3]) : 0,
                              rq.scalars_in > 4 ? rq.in[4] : 0, frame ? &*frame : nullptr);
          if (frame) {
            frame->mark(FrameTrace::Returned);
            frame->finish(static_cast<uint32_t>(rp.result));
          }
          break;
        }
        case gpulink::kShown: {
          if (!display_out_) {
            rp.result = kIOReturnUnsupported;
            break;
          }
          DisplayOut::Shown shown[gpulink::kShownMax];
          const unsigned feedback = rq.scalars_in >= 2 ? static_cast<unsigned>(rq.in[1]) : 0;
          const unsigned stride = gpulink::shown_stride(feedback);
          const int n = display_out_->take_shown(shown, (gpulink::kScalars - 1) / stride,
                                                 std::min<uint64_t>(rq.scalars_in ? rq.in[0] : 0, 5000), feedback);
          rp.scalars_out = static_cast<uint32_t>(1 + stride * n);
          rp.out[0] = static_cast<uint64_t>(n);
          for (int k = 0; k < n; ++k) {
            rp.out[1 + stride * k] = shown[k].swap;
            rp.out[2 + stride * k] = shown[k].glass_ns;
            rp.out[3 + stride * k] = shown[k].lead_ns;
            if (stride >= 4) rp.out[4 + stride * k] = shown[k].budget;
            if (stride == 5) rp.out[5 + stride * k] = shown[k].delivery;
          }
          break;
        }
        case gpulink::kSurfaceRam:
          if (!surfaces_in_place_) {
            rp.result = kIOReturnUnsupported;
            break;
          }
          rp.scalars_out = 2;
          rp.out[0] = ram_size_;
          rp.out[1] = gpulink::kSurfacePolling;
          pass_fd = ram_fd_;
          break;
        case gpulink::kSurfacePublish: {
          if (rq.scalars_in != 1 || !rq.in[0] || rq.in[0] > UINT32_MAX) {
            rp.result = kIOReturnBadArgument;
            break;
          }
          std::lock_guard<std::mutex> hold(surface_lock_);
          auto it = surfaces_.find(static_cast<uint32_t>(rq.in[0]));
          if (it != surfaces_.end()) {
            SurfaceBlock& b = it->second;
            if (!b.making && !b.releasing && !b.syncing && !b.written && b.writes.empty())
              store64(region_ + b.offset + kSurfaceGenAt, ++b.cpu_gen);
          }
          rp.result = kIOReturnSuccess;
          break;
        }
        case gpulink::kSurfaceLock:
          rp.result = surface_lock(fd, static_cast<uint32_t>(rq.in[0]), rq.in[1] != 0);
          break;
        case gpulink::kSurfacePoll: {
          std::lock_guard<std::mutex> hold(surface_lock_);
          rp.scalars_out = 1;
          ++surface_polls_;
          surface_checks_ += rq.scalars_in;
          for (uint32_t i = 0; i < rq.scalars_in; ++i) {
            if (surfaces_.count(static_cast<uint32_t>(rq.in[i]))) ++surface_deferred_;
            else rp.out[0] |= uint64_t{1} << i;
          }
          break;
        }
        case gpulink::kSurfaceClientGone: {
          std::lock_guard<std::mutex> hold(lock_);
          const uint64_t id = rq.in[0];
          if (rq.scalars_in != 1 || !id || id > client_ids_) {
            rp.result = kIOReturnBadArgument;
            break;
          }
          auto it = clients_.find(id);
          rp.scalars_out = 1;
          if (it == clients_.end() || it->second->drained) rp.out[0] = id;
          break;
        }
        case gpulink::kSurfaceGone:
          rp.result = surface_gone(fd, static_cast<uint32_t>(rq.in[0]));
          break;
        case gpulink::kFrameThread: {
          const uint64_t kind = rq.scalars_in > 1 ? rq.in[1] : 0;
          rp.result = frame_thread(fd, rq.scalars_in ? static_cast<int32_t>(rq.in[0]) : 0,
                                   kind == 1, kind == 2);
          break;
        }
        case gpulink::kEventExport:
        case gpulink::kEventImport:
        case gpulink::kMethod:
          if (!client) {
            rp.result = kIOReturnNotOpen;
            break;
          }
          rp.scalars_out = rq.scalars_out;
          rp.result = call(*client, fd, peer.get(), rq, packet.data() + sizeof rq, rp, struct_out);
          if (rp.result != kIOReturnSuccess)
            VERBOSE("client %llu: op %u selector %#x -> %#x", (unsigned long long)client->id, rq.op,
                    rq.selector, rp.result);
          break;
        default:
          rp.result = kIOReturnUnsupported;
      }
      rp.struct_out_size = static_cast<uint32_t>(struct_out.size());
      if (!send_packet(fd, rp, struct_out, pass_fd)) break;
    }
    if (peer) {
      {
        std::lock_guard<std::mutex> hold(lock_);
        conn_clients_.erase(peer->id);
      }
      peers_.remove(peer->id, fd);
    }
    if (client) detach(client);
    close(fd);
  }

  std::string records(volatile uint8_t* ring, uint64_t data) {
    const uint64_t producer = load64(ring + kProducer);
    std::string all;
    if (producer > data) return "wrapped";
    for (uint64_t at = 0; at + 8 <= producer;) {
      uint32_t words[2];
      memcpy(words, const_cast<uint8_t*>(ring + RGFX_RING_HEADER_SIZE + at), sizeof words);
      if (words[1] < 8 || words[1] % 8) break;
      uint64_t seqno = 0, object = 0;
      if (words[1] >= 16) memcpy(&seqno, const_cast<uint8_t*>(ring + RGFX_RING_HEADER_SIZE + at + 8), 8);
      if (words[1] >= 24) memcpy(&object, const_cast<uint8_t*>(ring + RGFX_RING_HEADER_SIZE + at + 16), 8);
      char one[64];
      snprintf(one, sizeof one, "%u/%llu:%llx(%u) ", words[0], (unsigned long long)seqno,
               (unsigned long long)(object & 0xffffffff), words[1]);
      all += one;
      if (words[0] == RGFX_CMD_COMMAND_BUFFER && words[1] >= sizeof(RgfxCommandBuffer)) {
        all += "{";
        const uint8_t* ops = const_cast<uint8_t*>(ring + RGFX_RING_HEADER_SIZE + at) + sizeof(RgfxCommandBuffer);
        for (uint64_t o = 0; o + sizeof(RgfxOpHeader) <= words[1] - sizeof(RgfxCommandBuffer);) {
          RgfxOpHeader h;
          memcpy(&h, ops + o, sizeof h);
          if (h.len < sizeof h || h.len % 8) break;
          snprintf(one, sizeof one, "%u", static_cast<unsigned>(h.tag));
          all += one;
          if (h.len > sizeof h && h.len <= sizeof h + 32) {
            all += "[";
            for (uint64_t b = sizeof h; b + 8 <= h.len; b += 8) {
              uint64_t v;
              memcpy(&v, ops + o + b, 8);
              snprintf(one, sizeof one, "%llx ", (unsigned long long)v);
              all += one;
            }
            all += "]";
          }
          all += " ";
          o += h.len;
        }
        all += "} ";
      }
      at += words[1];
    }
    if (all.size() > 6000) all = "... " + all.substr(all.size() - 6000);
    return all;
  }

  void dump() {
    {
      std::lock_guard<std::mutex> hold(lock_);
      say("display: context %u, queue %#llx, %zu event ports", display_context_,
          (unsigned long long)display_queue_, events_.size());
      for (const auto& [name, e] : events_)
        if (e.exported || e.display_obj)
          say("  event port %llu:%s display event %#llx value %llu", (unsigned long long)name,
              e.exported ? "" : " not exported,", (unsigned long long)e.display_obj,
              (unsigned long long)e.value);
    }
    std::lock_guard<std::mutex> hold(lock_);
    say("control ring: posted %llu taken by the host %llu (idle %u); answers %llu taken %llu (armed %u); raised %llu",
        (unsigned long long)load64(ring0_submit() + kProducer), (unsigned long long)load64(ring0_submit() + kConsumer),
        load32(ring0_submit() + kConsumerIdle), (unsigned long long)load64(ring0_complete() + kProducer),
        (unsigned long long)load64(ring0_complete() + kConsumer), load32(ring0_complete() + kArmed),
        (unsigned long long)raised_);
    for (const auto& [seqno, w] : waiters_)
      say("  control message %llu (type %u) waits for its answer (type %u)", (unsigned long long)seqno,
          w.sent_type, w.type);
    {
      std::lock_guard<std::mutex> presents(present_lock_);
      for (const auto& [seqno, surface] : presents_)
        say("  the present of surface %u (control message %llu) is not answered", surface,
            (unsigned long long)seqno);
    }
    {
      std::lock_guard<std::mutex> surfaces(surface_lock_);
      say("surfaces: %zu blocks in place; %llu made, %llu locks, %llu downloads", surfaces_.size(),
          (unsigned long long)surface_serials_, (unsigned long long)surface_locks_,
          (unsigned long long)surface_downloads_);
      say("surface polls: %llu batches, %llu checks, %llu deferred", (unsigned long long)surface_polls_,
          (unsigned long long)surface_checks_, (unsigned long long)surface_deferred_);
      for (const auto& [id, b] : surfaces_)
        say("  surface %u: block %#llx, %llu KiB at %#llx, %zu holders, generation %llu%s%s%s, %zu writes pending",
            id, (unsigned long long)b.offset, (unsigned long long)(b.length >> 10),
            (unsigned long long)b.ram_offset, b.holds.size(), (unsigned long long)b.cpu_gen,
            b.making ? ", making" : "", b.releasing ? ", releasing" : "", b.written ? ", written" : "",
            b.writes.size());
    }
    for (auto& [id, c] : clients_) {
      say("client %llu (%s): context %llu, %zu queues, %d calls in flight, wakes %llu%s", (unsigned long long)id,
          c->name.c_str(), (unsigned long long)c->context, c->queues.size(), c->calls,
          (unsigned long long)c->wakes, c->closed.load() ? ", closing" : "");
      for (Queue& q : c->queues) {
        volatile uint8_t* submit = region_ + q.create.submit_offset;
        volatile uint8_t* complete = region_ + q.create.complete_offset;
        say("  queue %#llx: posted %llu taken by the host %llu (idle %u); answers %llu taken %llu (armed %u), last look %llu",
            (unsigned long long)q.create.obj_id, (unsigned long long)load64(submit + kProducer),
            (unsigned long long)load64(submit + kConsumer), load32(submit + kConsumerIdle),
            (unsigned long long)load64(complete + kProducer), (unsigned long long)load64(complete + kConsumer),
            load32(complete + kArmed), (unsigned long long)q.last_producer);
        for (const char* which : {"posted", "answers"}) {
          const std::string all = which[0] == 'p' ? records(submit, q.create.submit_data_size)
                                                  : records(complete, q.create.complete_data_size);
          for (size_t at = 0; at < all.size(); at += 700)
            say("    %s: %s", which, all.substr(at, 700).c_str());
        }
      }
    }
  }

 private:
  static constexpr uint32_t kDeferredAnswers = 256;
  static constexpr uint32_t kDeferredPerContext = 64;
  using DeferredAnswers = RgfxDeferredAnswers<kDeferredAnswers, kDeferredPerContext, kLifecycleReplyMax>;
  using SharedPipelines = RgfxSharedPipelines<256, 8>;

  struct Waiter {
    Waiter(uint32_t type, uint32_t sent_type, bool seed = false, uint32_t seed_order = 0)
        : type(type), sent_type(sent_type), seed(seed), seed_order(seed_order) {}
    uint32_t type;
    uint32_t sent_type;
    bool seed;
    uint32_t seed_order;
    std::condition_variable changed;
    std::vector<uint8_t> reply;
    bool done = false;
  };

  using SizeDescKey = std::array<uint8_t, sizeof(RgfxTextureDescriptor)>;
  struct SizeDescHash {
    size_t operator()(const SizeDescKey& k) const {
      return std::hash<std::string_view>{}({reinterpret_cast<const char*>(k.data()), k.size()});
    }
  };
  static constexpr size_t kSizeCacheGenMax = 8192;

  static SizeDescKey make_size_key(const uint8_t* desc_bytes) {
    RgfxTextureDescriptor desc = {};
    memcpy(&desc, desc_bytes, sizeof desc);
    desc.swizzle = 0;
    desc.reserved_2c = 0;
    SizeDescKey key;
    memcpy(key.data(), &desc, key.size());
    return key;
  }

  void rotate_size_cache() {
    size_cache_cur_.swap(size_cache_prev_);
    size_cache_cur_.clear();
  }

  bool lookup_size_cache(const SizeDescKey& key, RgfxSizeAndAlign* out_val) {
    std::lock_guard<std::mutex> hold(size_cache_lock_);
    auto it = size_cache_cur_.find(key);
    if (it != size_cache_cur_.end()) {
      *out_val = it->second;
      return true;
    }
    auto pit = size_cache_prev_.find(key);
    if (pit == size_cache_prev_.end()) return false;
    auto node = size_cache_prev_.extract(pit);
    *out_val = node.mapped();
    if (size_cache_cur_.size() >= kSizeCacheGenMax) rotate_size_cache();
    size_cache_cur_.insert(std::move(node));
    return true;
  }

  void store_size_cache(const SizeDescKey& key, const RgfxSizeAndAlign& val) {
    std::lock_guard<std::mutex> hold(size_cache_lock_);
    if (size_cache_cur_.size() >= kSizeCacheGenMax) {
      if (size_cache_cur_.count(key)) return;
      rotate_size_cache();
    }
    size_cache_cur_.try_emplace(key, val);
  }

  uint32_t read_reg(uint32_t offset) { return rvg_graphics_device_mmio_read(device_, offset); }
  void write_reg(uint32_t offset, uint32_t value) {
    rvg_graphics_device_mmio_write_taking(device_, offset, value);
  }
  volatile uint8_t* ring0_submit() const { return region_ + RGFX_CONTROL_SUBMIT_OFFSET; }
  volatile uint8_t* ring0_complete() const { return region_ + RGFX_CONTROL_COMPLETE_OFFSET; }
  void arm_control() {
    store32(ring0_complete() + kArmed, 1);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
  }

  int find_region_file() {
    FILE* maps = fopen("/proc/self/maps", "r");
    if (!maps) return -1;
    unsigned long long inode = 0;
    char line[512];
    while (fgets(line, sizeof line, maps)) {
      unsigned long long lo, hi, off, ino;
      unsigned maj, min;
      char perms[8];
      if (sscanf(line, "%llx-%llx %7s %llx %x:%x %llu", &lo, &hi, perms, &off, &maj, &min, &ino) == 7 &&
          lo == reinterpret_cast<uintptr_t>(region_) && off == 0) {
        inode = ino;
        break;
      }
    }
    fclose(maps);
    if (!inode) return -1;
    DIR* dir = opendir("/proc/self/fd");
    if (!dir) return -1;
    int found = -1;
    while (dirent* e = readdir(dir)) {
      int fd = atoi(e->d_name);
      struct stat st;
      if (e->d_name[0] == '.' || fd == dirfd(dir) || fstat(fd, &st) != 0) continue;
      if (S_ISREG(st.st_mode) && st.st_ino == inode && static_cast<uint64_t>(st.st_size) >= size_) {
        found = fcntl(fd, F_DUPFD_CLOEXEC, 3);
        break;
      }
    }
    closedir(dir);
    if (found < 0) return -1;
    void* probe = mmap(nullptr, 4096, PROT_READ, MAP_SHARED, found, RGFX_CONTROL_COMPLETE_OFFSET);
    if (probe == MAP_FAILED) {
      close(found);
      return -1;
    }
    const uint32_t before = load32(ring0_complete() + kArmed);
    store32(ring0_complete() + kArmed, before ^ 1);
    const bool same = load32(static_cast<uint8_t*>(probe) + kArmed) == (before ^ 1);
    store32(ring0_complete() + kArmed, before);
    munmap(probe, 4096);
    if (!same) {
      close(found);
      return -1;
    }
    return found;
  }

  static void raise(void* ctx, uint32_t vector) {
    Host* h = static_cast<Host*>(ctx);
    if (vector != RGFX_CONTROL_VECTOR) return;
    std::lock_guard<std::mutex> hold(h->irq_lock_);
    h->raised_++;
    h->irq_changed_.notify_all();
  }

  void service_loop() {
    pthread_setname_np(pthread_self(), "gpu-service");
    perf_.place_thread(static_cast<int32_t>(syscall(SYS_gettid)), "gpu-service");
    apply_placement();
    const uint64_t data = RGFX_CONTROL_RING_DATA_SIZE;
    uint64_t serviced = 0;
    for (;;) {
      {
        std::unique_lock<std::mutex> hold(irq_lock_);
        irq_changed_.wait(hold, [&] { return raised_ != serviced; });
        serviced = raised_;
      }
      struct PendingReply {
        uint64_t seqno;
        uint32_t type;
        std::vector<uint8_t> bytes;
      };
      std::vector<PendingReply> pending_replies;
      bool copied = false;
      auto flush_control = [&]() {
        if (copied) {
          copy_changed_.notify_all();
          copied = false;
        }
        if (!pending_replies.empty()) {
          bool deferred_answered = false;
          {
            std::lock_guard<std::mutex> hold(lock_);
            for (auto& msg : pending_replies) {
              auto it = waiters_.find(msg.seqno);
              if (it != waiters_.end()) {
                if (it->second.seed && msg.type == RGFX_EVT_PIPELINE_REFLECTION) {
                  if (shared_pipelines_)
                    shared_pipelines_->seed(msg.bytes.data(), static_cast<uint32_t>(msg.bytes.size()),
                                            it->second.seed_order++);
                  continue;
                }
                if (it->second.type == msg.type) {
                  it->second.reply = std::move(msg.bytes);
                  it->second.done = true;
                  it->second.changed.notify_one();
                  if (it->second.sent_type == RGFX_CMD_BLOCK_RELEASE) returns_changed_.notify_one();
                }
                continue;
              }
              RgfxMsgHeader mh = {};
              memcpy(&mh, msg.bytes.data(), sizeof mh);
              bool refused = false;
              uint8_t refused_key[DeferredAnswers::kKeyBytes] = {};
              if (msg.bytes.size() >= sizeof(RgfxMsgHeader) &&
                  deferred_answers_.answer(mh, msg.bytes.data() + sizeof(RgfxMsgHeader),
                                           static_cast<uint32_t>(msg.bytes.size() - sizeof(RgfxMsgHeader)),
                                           &refused, refused_key)) {
                if (shared_pipelines_)
                  shared_pipelines_->answered(msg.bytes.data(), static_cast<uint32_t>(msg.bytes.size()),
                                              refused ? refused_key : nullptr);
                deferred_answered = true;
              }
            }
            pending_replies.clear();
          }
          if (deferred_answered) deferred_changed_.notify_all();
        }
      };
      for (;;) {
        uint64_t produced = load64(ring0_complete() + kProducer);
        while (consumed_ != produced) {
          volatile uint8_t* rec = ring0_complete() + RGFX_RING_HEADER_SIZE + consumed_ % data;
          RgfxMsgHeader h = {};
          memcpy(&h, const_cast<uint8_t*>(rec), sizeof(uint32_t) * 2);
          if (h.size < 8 || h.size % 8 || h.size > data - consumed_ % data) {
            say("a broken record on the control completion ring (type %u, size %u)", h.type, h.size);
            abort();
          }
          const auto* record = const_cast<const uint8_t*>(rec);
          std::vector<uint8_t> bytes;
          RgfxComplete complete;
          const bool plain = h.type == RGFX_EVT_COMPLETE && h.size == sizeof complete;
          if (plain) {
            memcpy(&complete, record, sizeof complete);
            h.seqno = complete.header.seqno;
          } else if (h.type == kPresentCopied && h.size >= sizeof h) {
            memcpy(&h.seqno, record + offsetof(RgfxMsgHeader, seqno), sizeof h.seqno);
          } else if (h.type != RGFX_MSG_PAD && h.size >= sizeof h) {
            bytes.assign(record, record + h.size);
            memcpy(&h.seqno, bytes.data() + offsetof(RgfxMsgHeader, seqno), sizeof h.seqno);
          }
          consumed_ += h.size;
          store64(ring0_complete() + kConsumer, consumed_);
          if (h.type == RGFX_MSG_PAD || h.size < sizeof h) continue;
          if (h.type == kPresentCopied) {
            {
              std::lock_guard<std::mutex> hold(present_lock_);
              auto pending = copies_.find(h.seqno);
              if (pending != copies_.end()) {
                pending->second = CopyState::kDrawn;
                copied = true;
              }
            }
            if (copied) flush_control();
            continue;
          }
          if (h.type == RGFX_EVT_COMPLETE) {
            if (present_answered(h.seqno, plain ? complete.status : status_of(bytes))) continue;
            if (plain) {
              bytes.resize(sizeof complete);
              memcpy(bytes.data(), &complete, sizeof complete);
            }
          }
          pending_replies.push_back({h.seqno, h.type, std::move(bytes)});
          if (pending_replies.size() >= 64) flush_control();
        }
        flush_control();
        arm_control();
        if (load64(ring0_complete() + kProducer) == consumed_) break;
      }
      take_display_ring();
      std::vector<std::string> deferred_logs;
      {
        std::lock_guard<std::mutex> hold(lock_);
        for (auto& [id, c] : clients_) {
          bool client_woke = false;
          for (Queue& q : c->queues) {
            volatile uint8_t* complete = region_ + q.create.complete_offset;
            uint64_t producer = load64(complete + kProducer);
            if (g_verbose) note_posted(*c, q);
            if (producer == q.last_producer) continue;
            const bool moved = note_completed(*c, q, complete, producer, &deferred_logs);
            if (moved) queue_waiters_.completed(q.create.obj_id, q.completed);
            q.last_producer = producer;
            if (producer != load64(complete + kConsumer)) {
              c->wakes++;
              client_woke = true;
            }
          }
          if (client_woke) c->wakes_changed.notify_all();
        }
      }
      for (const std::string& line : deferred_logs) say("%s", line.c_str());
    }
  }

  void take_display_ring() {
    const uint64_t at = display_complete_.load();
    if (!at) return;
    volatile uint8_t* ring = region_ + at;
    std::array<RgfxEventSignalled, 64> signals;
    size_t count = 0;
    auto flush_signals = [&] {
      if (!count) return;
      bool advanced = false;
      {
        std::lock_guard<std::mutex> hold(lock_);
        for (size_t i = 0; i < count; ++i)
          if (display_events_.advance(signals[i].obj_id, signals[i].value)) advanced = true;
      }
      count = 0;
      if (advanced) events_changed_.notify_all();
    };
    for (;;) {
      const uint64_t produced = load64(ring + kProducer);
      while (display_consumed_ != produced) {
        volatile uint8_t* rec = ring + RGFX_RING_HEADER_SIZE + display_consumed_ % kDisplayRing;
        uint32_t words[2];
        memcpy(words, const_cast<uint8_t*>(rec), sizeof words);
        if (words[1] < 8 || words[1] % 8 || words[1] > kDisplayRing - display_consumed_ % kDisplayRing) {
          flush_signals();
          say("a broken record on the display's ring (type %u, size %u)", words[0], words[1]);
          display_complete_.store(0);
          return;
        }
        RgfxEventSignalled s = {};
        if (words[0] == RGFX_EVT_EVENT_SIGNALLED && words[1] >= sizeof s)
          memcpy(&s, const_cast<uint8_t*>(rec), sizeof s);
        if (s.obj_id) signals[count++] = s;
        display_consumed_ += words[1];
        store64(ring + kConsumer, display_consumed_);
        if (count == signals.size()) flush_signals();
      }
      flush_signals();
      store32(ring + kArmed, 1);
      __atomic_thread_fence(__ATOMIC_SEQ_CST);
      if (load64(ring + kProducer) == display_consumed_) break;
    }
  }

  uint64_t wait_ring0_room(uint64_t size) {
    const uint64_t data = RGFX_CONTROL_RING_DATA_SIZE;
    const uint64_t left = data - produced_ % data;
    const uint64_t pad = left < size ? left : 0;
    for (int spins = 0; data - (produced_ - load64(ring0_submit() + kConsumer)) < pad + size;
         spins++) {
      if (load32(ring0_submit() + kConsumerIdle) == 1) write_reg(RGFX_REG_DOORBELL, RGFX_CONTROL_RING_ID);
      std::this_thread::sleep_for(std::chrono::microseconds(spins < 100 ? 50 : 1000));
    }
    return pad;
  }

  uint32_t write_ring0_record(ControlMessage message, uint64_t seqno, uint64_t pad) {
    const uint64_t data = RGFX_CONTROL_RING_DATA_SIZE;
    if (pad) {
      uint32_t words[2] = {RGFX_MSG_PAD, static_cast<uint32_t>(pad)};
      memcpy(const_cast<uint8_t*>(ring0_submit() + RGFX_RING_HEADER_SIZE + produced_ % data), words,
             sizeof words);
      produced_ += pad;
    }
    RgfxMsgHeader h;
    memcpy(&h, message.data, sizeof h);
    h.size = static_cast<uint32_t>(message.size);
    h.seqno = seqno;
    uint8_t* at = const_cast<uint8_t*>(ring0_submit() + RGFX_RING_HEADER_SIZE + produced_ % data);
    memcpy(at, message.data, message.size);
    memcpy(at, &h, sizeof h);
    produced_ += message.size;
    return h.type;
  }

  void publish_ring0() {
    store64(ring0_submit() + kProducer, produced_);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (load32(ring0_submit() + kConsumerIdle) == 1) write_reg(RGFX_REG_DOORBELL, RGFX_CONTROL_RING_ID);
  }

  uint64_t submit_control(ControlMessage message, uint32_t reply_type, bool is_seed = false,
                          uint32_t seed_order = 0) {
    const uint64_t seqno = ++seqno_;
    const uint64_t pad = wait_ring0_room(message.size);
    const uint32_t type = write_ring0_record(message, seqno, pad);
    if (reply_type != 0) {
      std::lock_guard<std::mutex> hold(lock_);
      waiters_.try_emplace(seqno, reply_type, type, is_seed, seed_order);
    }
    publish_ring0();
    return seqno;
  }

  template <typename Gone>
  int32_t await_control(uint64_t seqno, std::vector<uint8_t>* reply, const std::atomic<bool>* closed,
                        Gone gone) {
    std::unique_lock<std::mutex> hold(lock_);
    auto it = waiters_.find(seqno);
    Waiter& waiter = it->second;
    const bool answered = wait_for_control_reply(hold, waiter.changed, waiter.done, closed, gone);
    if (answered && reply) *reply = std::move(waiter.reply);
    waiters_.erase(it);
    return answered ? kIOReturnSuccess : kIOReturnAborted;
  }

  template <typename Gone>
  int32_t post(ControlMessage message, uint32_t reply_type, std::vector<uint8_t>* reply,
               uint64_t* out_seqno, Gone gone, bool is_seed = false, uint32_t seed_order = 0,
               const std::atomic<bool>* closed = nullptr) {
    uint64_t seqno;
    {
      std::lock_guard<std::mutex> posting(post_lock_);
      seqno = submit_control(message, reply_type, is_seed, seed_order);
    }
    if (out_seqno) *out_seqno = seqno;
    return reply_type ? await_control(seqno, reply, closed, gone) : kIOReturnSuccess;
  }
  int32_t post(ControlMessage message, uint32_t reply_type = 0, std::vector<uint8_t>* reply = nullptr) {
    return post(message, reply_type, reply, nullptr, [] { return false; });
  }

  int32_t post_deferred(uint32_t context, ControlMessage message, uint64_t* out_seqno,
                        const uint8_t* key) {
    std::lock_guard<std::mutex> posting(post_lock_);
    const uint64_t pad = wait_ring0_room(message.size);
    int slot = -1;
    {
      std::lock_guard<std::mutex> hold(lock_);
      slot = deferred_answers_.reserve(context, key);
    }
    if (slot < 0) return kIOReturnNoResources;
    const uint64_t seqno = ++seqno_;
    __atomic_store_n(deferred_answers_.seqnoOf(slot), seqno, __ATOMIC_RELEASE);
    write_ring0_record(message, seqno, pad);
    publish_ring0();
    if (out_seqno) *out_seqno = seqno;
    return kIOReturnSuccess;
  }

  void seed_shared_pipelines() {
    constexpr uint32_t kSeedBatch = 64;
    static_assert(kSeedBatch * SharedPipelines::kKeyedReplyBytes <= RGFX_CONTROL_RING_DATA_SIZE / 4,
                  "a seed's answers leave the completion ring room");
    uint32_t handed = 0;
    while (handed < SharedPipelines::kSeeds) {
      RgfxPipelineAnswersQuery query = {};
      query.header.type = RGFX_CMD_PIPELINE_ANSWERS;
      query.first = handed;
      query.most = kSeedBatch;
      std::vector<uint8_t> reply;
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
      const int32_t r = post(bytes_of(query), RGFX_EVT_COMPLETE, &reply, nullptr,
                             [&] { return std::chrono::steady_clock::now() >= deadline; },
                             true, handed);
      const uint32_t count = reply.size() >= sizeof(RgfxComplete) ? status_of(reply) : 0;
      if (r != kIOReturnSuccess || reply.size() < sizeof(RgfxComplete) || count > kSeedBatch) {
        VERBOSE("pipeline answers stopped at %u (result %d, count %u)", handed, r, count);
        break;
      }
      handed += count;
      if (count < kSeedBatch) break;
    }
    uint32_t kept = 0;
    {
      std::lock_guard<std::mutex> hold(lock_);
      kept = shared_pipelines_->size();
    }
    VERBOSE("pipeline answers: %u from earlier runs, %u kept", handed, kept);
  }

  void post_run(const uint8_t* messages, uint32_t count) {
    const uint64_t data = RGFX_CONTROL_RING_DATA_SIZE;
    std::lock_guard<std::mutex> posting(post_lock_);
    for (uint32_t i = 0; i < count; i++) {
      RgfxMsgHeader h = {};
      memcpy(&h, messages, sizeof h);
      h.seqno = ++seqno_;
      const uint64_t left = data - produced_ % data;
      const uint64_t pad = left < h.size ? left : 0;
      for (int spins = 0; data - (produced_ - load64(ring0_submit() + kConsumer)) < pad + h.size; spins++) {
        store64(ring0_submit() + kProducer, produced_);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        if (load32(ring0_submit() + kConsumerIdle) == 1) write_reg(RGFX_REG_DOORBELL, RGFX_CONTROL_RING_ID);
        std::this_thread::sleep_for(std::chrono::microseconds(spins < 100 ? 50 : 1000));
      }
      if (pad) {
        uint32_t words[2] = {RGFX_MSG_PAD, static_cast<uint32_t>(pad)};
        memcpy(const_cast<uint8_t*>(ring0_submit() + RGFX_RING_HEADER_SIZE + produced_ % data), words,
               sizeof words);
        produced_ += pad;
      }
      uint8_t* at = const_cast<uint8_t*>(ring0_submit() + RGFX_RING_HEADER_SIZE + produced_ % data);
      memcpy(at, messages, h.size);
      memcpy(at, &h, sizeof h);
      produced_ += h.size;
      messages += h.size;
    }
    store64(ring0_submit() + kProducer, produced_);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (load32(ring0_submit() + kConsumerIdle) == 1) write_reg(RGFX_REG_DOORBELL, RGFX_CONTROL_RING_ID);
  }

  bool pipeline_refusal_key(uint32_t type, const uint8_t* message, uint64_t size, uint64_t* key) {
    size_t skip;
    if (type == RGFX_CMD_RENDER_PIPELINE_CREATE && size >= sizeof(RgfxRenderPipelineCreate))
      skip = offsetof(RgfxRenderPipelineCreate, vertex_name_offset);
    else if (type == RGFX_CMD_COMPUTE_PIPELINE_CREATE && size >= sizeof(RgfxComputePipelineCreate))
      skip = offsetof(RgfxComputePipelineCreate, name_offset);
    else
      return false;
    if (size <= skip) return false;
    uint64_t h = 1469598103934665603ull;
    auto mix = [&h](const uint8_t* p, size_t n) {
      for (size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= 1099511628211ull;
      }
    };
    mix(reinterpret_cast<const uint8_t*>(&type), sizeof type);
    if (type == RGFX_CMD_RENDER_PIPELINE_CREATE) {
      RgfxRenderPipelineCreate m;
      memcpy(&m, message, sizeof m);
      mix(reinterpret_cast<const uint8_t*>(&m.vertex_library_obj_id), sizeof m.vertex_library_obj_id);
      mix(reinterpret_cast<const uint8_t*>(&m.fragment_library_obj_id), sizeof m.fragment_library_obj_id);
    } else {
      RgfxComputePipelineCreate m;
      memcpy(&m, message, sizeof m);
      mix(reinterpret_cast<const uint8_t*>(&m.function_library_obj_id), sizeof m.function_library_obj_id);
    }
    mix(message + skip, static_cast<size_t>(size - skip));
    *key = h ? h : 1;
    return true;
  }

  void pipeline_refused(const std::string& client, uint32_t type, const uint8_t* message, uint64_t size,
                        uint32_t status) {
    static std::atomic<uint32_t> refused{0};
    uint32_t n = ++refused;
    if (n > 64) return;
    std::string name;
    if (type == RGFX_CMD_RENDER_PIPELINE_CREATE && size >= sizeof(RgfxRenderPipelineCreate)) {
      RgfxRenderPipelineCreate m;
      memcpy(&m, message, sizeof m);
      if (m.fragment_name_offset <= size && m.fragment_name_len <= size - m.fragment_name_offset)
        name.assign(reinterpret_cast<const char*>(message) + m.fragment_name_offset, m.fragment_name_len);
    } else if (type == RGFX_CMD_COMPUTE_PIPELINE_CREATE && size >= sizeof(RgfxComputePipelineCreate)) {
      RgfxComputePipelineCreate m;
      memcpy(&m, message, sizeof m);
      if (m.name_offset <= size && m.name_len <= size - m.name_offset)
        name.assign(reinterpret_cast<const char*>(message) + m.name_offset, m.name_len);
    }
    say("pipeline refused: client %s, %s pipeline %s: status %u%s", client.c_str(),
        type == RGFX_CMD_RENDER_PIPELINE_CREATE ? "render" : type == RGFX_CMD_COMPUTE_PIPELINE_CREATE ? "compute" : "other",
        name.empty() ? "(unnamed)" : name.c_str(), status, n == 64 ? " (no more of these this run)" : "");
  }

  static uint32_t status_of(const std::vector<uint8_t>& reply) {
    RgfxComplete complete = {};
    if (reply.size() < sizeof complete) return RGFX_STATUS_INVALID_ARGUMENT;
    memcpy(&complete, reply.data(), sizeof complete);
    return complete.status;
  }

  int32_t frame_thread(int fd, int32_t tid, bool compositor, bool launch = false) {
    ucred cred = {};
    socklen_t len = sizeof cred;
    char task[64];
    if (tid <= 0 || getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0) return kIOReturnBadArgument;
    snprintf(task, sizeof task, "/proc/%d/task/%d", cred.pid, tid);
    if (access(task, F_OK) != 0) return kIOReturnBadArgument;
    if (g_frame_hint) frame_hint_.add_guest(tid, compositor, launch);
    return kIOReturnSuccess;
  }

  static std::string peer_name(int fd) {
    ucred cred = {};
    socklen_t len = sizeof cred;
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0) return "?";
    char path[64], name[64] = "?";
    snprintf(path, sizeof path, "/proc/%d/comm", cred.pid);
    if (FILE* f = fopen(path, "r")) {
      if (fgets(name, sizeof name, f)) name[strcspn(name, "\n")] = 0;
      fclose(f);
    }
    return std::to_string(cred.pid) + " " + name;
  }

  Client* new_client(int peer) {
    auto c = std::make_unique<Client>();
    c->name = peer_name(peer);
    uint64_t key = 0;
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
      if (read(fd, &key, sizeof key) != static_cast<ssize_t>(sizeof key)) key = 0;
      close(fd);
    }
    std::lock_guard<std::mutex> hold(lock_);
    c->id = ++client_ids_;
    c->key = key ^ (c->id * 0x9e3779b97f4a7c15ull);
    c->connections = 1;
    Client* raw = c.get();
    clients_[c->id] = std::move(c);
    VERBOSE("client %llu opened (%s)", (unsigned long long)raw->id, raw->name.c_str());
    return raw;
  }

  Client* attach(uint64_t id, uint64_t key) {
    std::lock_guard<std::mutex> hold(lock_);
    auto it = clients_.find(id);
    if (it == clients_.end() || it->second->key != key || it->second->closed) return nullptr;
    it->second->connections++;
    return it->second.get();
  }

  void detach(Client* c) {
    bool closer = false;
    {
      std::unique_lock<std::mutex> hold(lock_);
      if (!c->closed) {
        c->closed = true;
        queue_waiters_.cancel(c->id);
        closer = true;
        c->wakes_changed.notify_all();
        deferred_changed_.notify_all();
        for (auto& [seqno, waiter] : waiters_) waiter.changed.notify_one();
        c->wakes_changed.wait(hold, [&] { return c->calls == 0; });
      }
    }
    if (closer) close_context(*c);
    std::lock_guard<std::mutex> hold(lock_);
    if (closer) c->drained = true;
    if (--c->connections == 0) {
      VERBOSE("client %llu gone (%s)", (unsigned long long)c->id, c->name.c_str());
      clients_.erase(c->id);
    }
  }

  void close_context(Client& c) {
    std::vector<Queue> queues;
    std::map<uint64_t, uint64_t> blocks;
    bool had;
    {
      std::lock_guard<std::mutex> hold(lock_);
      queues.swap(c.queues);
      blocks.swap(c.blocks);
      if (!queues.empty()) queue_waiters_.removed();
      had = c.has_context;
    }
    if (!had) return;
    surface_let_go_all(c);
    for (const Queue& q : queues) {
      RgfxObjectDestroy destroy = {};
      destroy.header.type = RGFX_CMD_OBJECT_DESTROY;
      destroy.obj_id = q.create.obj_id;
      post(bytes_of(destroy));
    }
    RgfxContextClose close = {};
    close.header.type = RGFX_CMD_CONTEXT_CLOSE;
    close.context = c.context;
    std::vector<uint8_t> reply;
    post(bytes_of(close), RGFX_EVT_COMPLETE, &reply);
    const uint32_t status = status_of(reply);
    if (status != RGFX_STATUS_OK)
      say("context %u: its close was answered %u", c.context, status);
    surfaces_release_unheld(c);
    {
      std::lock_guard<std::mutex> hold(lock_);
      deferred_answers_.drop(c.context);
      deferred_changed_.notify_all();
      rgfxIdChunksHand(id_owners_, RGFX_RESOURCE_ID_SMALL_CHUNKS, &c, nullptr);
      rgfxContextSlotsGive(slots_, c.first_unit, c.units);
      c.has_context = false;
    }
    if (!blocks.empty()) {
      {
        std::lock_guard<std::mutex> reclaim(blocks_lock_);
        reclaiming_ += static_cast<uint32_t>(blocks.size());
      }
      for (const auto& [offset, bytes] : blocks) {
        zero_block(offset, bytes);
        {
          std::lock_guard<std::mutex> reclaim(blocks_lock_);
          give_block(offset, bytes);
          --reclaiming_;
        }
        blocks_changed_.notify_all();
      }
    }
    VERBOSE("context %u closed (%zu queues, %zu blocks)", c.context, queues.size(), blocks.size());
  }

  struct BlockReturn {
    Client* owner;
    uint64_t seqno, offset, bytes;
  };

  static constexpr uint64_t kDeferredBlock = 4 * 1024 * 1024;
  static constexpr size_t kReturnSlots = 8;

  bool room_to_defer(uint64_t offset) const {
    if (free_.empty() || !offset) return false;
    const uint64_t align = offset & -offset;
    const uint64_t spare = free_.rbegin()->second;
    return spare >= align - 1 && spare - (align - 1) >= returns_.size() * kDeferredBlock;
  }

  void finish_return(const BlockReturn& block) {
    std::vector<uint8_t> reply;
    bool asked = false;
    await_control(block.seqno, &reply, nullptr, [&] {
      if (!asked) asked = present_none("a block's release waits", block.offset);
      return false;
    });
    const auto status = status_of(reply);
    if (status == RGFX_STATUS_OK) {
      reclaim_block(block.offset, block.bytes);
    } else {
      say("context %u: the release of the block at %#llx was answered %u; it stays held",
          block.owner->context, (unsigned long long)block.offset, status);
    }
  }

  void return_block(Client& c, const RgfxBlockRelease& release, bool had_queue) {
    BlockReturn block{&c, 0, release.offset, release.size};
    {
      std::lock_guard<std::mutex> posting(post_lock_);
      block.seqno = submit_control(bytes_of(release), RGFX_EVT_COMPLETE);
    }
    if (surfaces_in_place_ && !had_queue && block.bytes <= kDeferredBlock) {
      std::lock_guard<std::mutex> blocks(blocks_lock_);
      if (room_to_defer(block.offset)) {
        std::lock_guard<std::mutex> hold(lock_);
        if (!c.closed && returns_count_ < returns_.size()) {
          ++c.calls;
          returns_[returns_count_] = block;
          ++returns_count_;
          returns_changed_.notify_one();
          return;
        }
      }
    }
    finish_return(block);
  }

  size_t ready_return() const {
    const size_t end = returns_count_;
    for (size_t i = 0; i < end; ++i)
      if (waiters_.at(returns_[i].seqno).done) return i;
    return end;
  }

  void pop_return(size_t i) {
    Client& owner = *returns_[i].owner;
    std::move(returns_.begin() + i + 1, returns_.begin() + returns_count_, returns_.begin() + i);
    --returns_count_;
    blocks_changed_.notify_all();
    if (--owner.calls == 0 && owner.closed) owner.wakes_changed.notify_all();
  }

  void release_loop() {
    pthread_setname_np(pthread_self(), "gpu-blocks");
    std::unique_lock<std::mutex> hold(lock_);
    for (;;) {
      returns_changed_.wait(hold, [&] { return returns_count_ != 0; });
      size_t i;
      if (!returns_changed_.wait_for(hold, std::chrono::milliseconds(200), [&] {
            i = ready_return();
            return i < returns_count_;
          })) {
        const uint64_t offset = returns_[0].offset;
        hold.unlock();
        present_none("a block's release waits", offset);
        hold.lock();
        continue;
      }
      const BlockReturn block = returns_[i];
      hold.unlock();
      finish_return(block);
      std::lock_guard<std::mutex> blocks(blocks_lock_);
      hold.lock();
      pop_return(i);
    }
  }

  struct BlockDeadline {
    std::chrono::steady_clock::time_point until{};
    uint64_t through = UINT64_MAX;
  };

  std::optional<uint64_t> pending_fit(const Client& caller, uint64_t through,
                                      uint64_t bytes, uint64_t align) const {
    std::array<std::pair<uint64_t, uint64_t>, kReturnSlots> spans;
    size_t n = 0;
    for (size_t i = 0; i < returns_count_; ++i) {
      const auto& block = returns_[i];
      if (block.owner != &caller || block.seqno > through) continue;
      uint64_t lo = block.offset, hi = lo + block.bytes;
      auto next = free_.lower_bound(lo);
      if (next != free_.end() && next->first == hi) hi += next->second;
      if (next != free_.begin()) {
        const auto& prev = *std::prev(next);
        if (prev.first + prev.second == lo) lo = prev.first;
      }
      spans[n++] = {lo, hi};
    }
    std::sort(spans.begin(), spans.begin() + n);
    uint64_t at = 0, end = 0;
    for (size_t i = 0; i < n; ++i) {
      const auto [lo, hi] = spans[i];
      if (!i || lo > end) at = (lo + align - 1) & ~(align - 1);
      end = std::max(end, hi);
      if (at <= end && end - at >= bytes) return at;
    }
    return std::nullopt;
  }

  bool wait_for_blocks(std::unique_lock<std::mutex>& blocks, BlockDeadline& deadline,
                       const Client* caller = nullptr, uint64_t bytes = 0, uint64_t align = 0) {
    constexpr auto interval = std::chrono::milliseconds(200);
    if (!returns_count_ && !reclaiming_) return false;
    const auto now = std::chrono::steady_clock::now();
    if (deadline.until == std::chrono::steady_clock::time_point{}) {
      deadline.until = now + interval;
      deadline.through = 0;
      for (size_t i = 0; i < returns_count_; ++i)
        deadline.through = std::max(deadline.through, returns_[i].seqno);
    }
    if (now < deadline.until) blocks_changed_.wait_until(blocks, deadline.until);
    else if (reclaiming_ || (caller && pending_fit(*caller, deadline.through, bytes, align)))
      blocks_changed_.wait_for(blocks, interval);
    else return false;
    return true;
  }

  bool take_block(uint64_t bytes, uint64_t align, uint64_t* offset,
                  const Client* caller = nullptr, uint64_t through = UINT64_MAX) {
    for (auto it = free_.begin(); it != free_.end(); ++it) {
      const uint64_t at = (it->first + align - 1) & ~(align - 1);
      if (at < it->first || at - it->first > it->second || it->second - (at - it->first) < bytes) continue;
      if (caller && returns_count_) {
        auto earlier = pending_fit(*caller, through, bytes, align);
        if (earlier && *earlier < at) return false;
      }
      const uint64_t lo = it->first, len = it->second;
      free_.erase(it);
      if (at > lo) free_[lo] = at - lo;
      if (lo + len > at + bytes) free_[at + bytes] = lo + len - (at + bytes);
      *offset = at;
      return true;
    }
    return false;
  }

  void zero_block(uint64_t offset, uint64_t bytes) {
    uint8_t* at = const_cast<uint8_t*>(region_) + offset;
    if (madvise(at, bytes, MADV_REMOVE) != 0) memset(at, 0, bytes);
  }

  void reclaim_block(uint64_t offset, uint64_t bytes) {
    {
      std::lock_guard<std::mutex> hold(blocks_lock_);
      ++reclaiming_;
    }
    zero_block(offset, bytes);
    {
      std::lock_guard<std::mutex> hold(blocks_lock_);
      give_block(offset, bytes);
      --reclaiming_;
    }
    blocks_changed_.notify_all();
  }

  void give_block(uint64_t offset, uint64_t bytes) {
    auto next = free_.lower_bound(offset);
    if (next != free_.end() && next->first == offset + bytes) {
      bytes += next->second;
      next = free_.erase(next);
    }
    if (next != free_.begin()) {
      auto prev = std::prev(next);
      if (prev->first + prev->second == offset) {
        prev->second += bytes;
        return;
      }
    }
    free_[offset] = bytes;
  }

  static bool in_blocks(const Client& c, uint64_t offset, uint64_t length) {
    auto it = c.blocks.upper_bound(offset);
    if (it == c.blocks.begin()) return false;
    --it;
    return offset - it->first <= it->second && length <= it->second - (offset - it->first);
  }

  bool destroy_queue_if_tracked(Client& c, uint64_t obj_id) {
    {
      std::lock_guard<std::mutex> hold(lock_);
      auto it = std::find_if(c.queues.begin(), c.queues.end(),
                             [&](const Queue& q) { return q.create.obj_id == obj_id; });
      if (it == c.queues.end()) return false;
      c.queues.erase(it);
      queue_waiters_.removed();
    }
    RgfxObjectDestroy destroy = {};
    destroy.header.type = RGFX_CMD_OBJECT_DESTROY;
    destroy.obj_id = obj_id;
    post(bytes_of(destroy));
    return true;
  }

  int32_t call(Client& c, int fd, const PeerWatcher::Watch* peer, const gpulink::Request& rq,
               const uint8_t* struct_in, gpulink::Reply& rp, std::vector<uint8_t>& struct_out) {
    {
      std::lock_guard<std::mutex> hold(lock_);
      if (c.closed) return kIOReturnNotOpen;
      c.calls++;
    }
    const auto began = g_verbose ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    int32_t r = dispatch(c, fd, peer, rq, struct_in, rp, struct_out);
    const uint64_t took =
        g_verbose
            ? std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - began).count()
            : 0;
    std::string call_log;
    {
      std::lock_guard<std::mutex> hold(lock_);
      if (--c.calls == 0 && c.closed) c.wakes_changed.notify_all();
      if (g_verbose) call_log = note_call(c, rq.op, rq.selector, took);
    }
    if (!call_log.empty()) say("%s", call_log.c_str());
    return r;
  }

  std::string note_call(Client& c, uint32_t op, uint32_t selector, uint64_t micros) {
    const auto now = std::chrono::steady_clock::now();
    if (c.calls_noted.empty()) c.calls_since = now;
    auto& one = c.calls_noted[(uint64_t{op} << 32) | selector];
    one.first++;
    one.second += micros;
    if (now - c.calls_since < std::chrono::seconds(1)) return {};
    constexpr uint64_t kAsleep = (uint64_t{gpulink::kMethod} << 32) | kRgfxAccelMethodWaitCompletions;
    std::string all, asleep;
    uint64_t count = 0, sum = 0;
    for (const auto& [key, v] : c.calls_noted) {
      char text[80];
      snprintf(text, sizeof text, " %u/%#x:%llux%.1fms", static_cast<unsigned>(key >> 32),
               static_cast<unsigned>(key & 0xffffffff), (unsigned long long)v.first, v.second / 1e3);
      if (key == kAsleep) {
        asleep = std::string(" asleep for completions:") + text;
        continue;
      }
      all += text;
      count += v.first, sum += v.second;
    }
    if (!c.submits_noted.empty()) all += "; submits by type";
    for (const auto& [type, n] : c.submits_noted) all += " " + std::to_string(type) + ":" + std::to_string(n);
    c.submits_noted.clear();
    if (c.refusal_cache_hits) {
      all += "; refusal cache hits " + std::to_string(c.refusal_cache_hits);
      c.refusal_cache_hits = 0;
    }
    if (!all.empty() && !asleep.empty()) all += ";";
    all += asleep;
    std::string line = format_log(
        "calls: %s: %llu in %.2f s, %.1f ms here;%s", c.name.c_str(), (unsigned long long)count,
        std::chrono::duration<double>(now - c.calls_since).count(), sum / 1e3, all.c_str());
    c.calls_noted.clear();
    return line;
  }

  int32_t dispatch(Client& c, int fd, const PeerWatcher::Watch* peer, const gpulink::Request& rq,
                   const uint8_t* struct_in, gpulink::Reply& rp, std::vector<uint8_t>& struct_out) {
    const uint64_t* in = rq.in;
    uint64_t* out = rp.out;
    const uint32_t n_in = rq.scalars_in, n_out = rq.scalars_out;
    const uint64_t word = (features_ & 7) | (taken_ & ~uint64_t{7});
    auto gone = [&] {
      if (peer && !peer->fallback.load(std::memory_order_acquire))
        return peer->gone.load(std::memory_order_acquire) || c.closed.load();
      if (peer_gone(fd)) return true;
      return c.closed.load();
    };
    if (rq.op != gpulink::kMethod) return event_call(c, rq, rp, gone);
    switch (rq.selector) {
      case kRgfxAccelMethodFeatures:
        if (n_in != 0 || n_out != 3) return kIOReturnBadArgument;
        out[0] = word;
        if (surfaces_in_place_) out[0] |= RGFX_FEATURE_SURFACE_CACHE_EVERY;
        out[1] = kRgfxKextFeatureZeroedBlocks | kRgfxKextFeatureContextSpan | batch_features_ |
                 kRgfxKextFeatureDeferredAnswers |
                 (taken_ & RGFX_FEATURE_PIPELINE_KEYS ? uint64_t{kRgfxKextFeatureSharedPipelines} : 0) |
                 (taken_ & RGFX_FEATURE_SHARED_EVENT_NAMES ? uint64_t{kRgfxKextFeatureSharedEvents} : 0);
        out[2] = kRgfxSelectorMap;
        return kIOReturnSuccess;
      case kRgfxAccelMethodDeviceInfo: {
        const uint64_t all = sizeof(RgfxDeviceInfo) + sizeof(RgfxVideoCaps);
        if (n_in != 0 || rq.struct_in_size != 0 ||
            (rq.struct_out_max != sizeof(RgfxDeviceInfo) && rq.struct_out_max != all))
          return kIOReturnBadArgument;
        const uint8_t* info = const_cast<uint8_t*>(region_) + RGFX_DEVICE_INFO_OFFSET;
        struct_out.assign(info, info + rq.struct_out_max);
        return kIOReturnSuccess;
      }
      case kRgfxAccelMethodOpenContext: {
        const bool span_asked = n_out == 6;
        if (n_in != 0 || (n_out != 5 && !span_asked)) return kIOReturnBadArgument;
        std::lock_guard<std::mutex> hold(lock_);
        if (!c.has_context) {
          const uint32_t want = span_asked ? context_units_ : kRgfxContextOldSpanUnits;
          uint32_t first = 0;
          if (!rgfxContextSlotsTake(slots_, want, true, &first)) {
            say("every context slot is held (%u of %u units free, %u asked)", slots_.freeUnits,
                kRgfxContextUnits, want);
            return kIOReturnNoResources;
          }
          c.first_unit = first;
          c.units = want;
          c.context = next_context_;
          next_context_ = next_context_ + 1 < kContextNumberLimit ? next_context_ + 1 : 1;
          c.has_context = true;
          VERBOSE("client %llu: context %u at unit %u (%u units)", (unsigned long long)c.id, c.context,
                  first, want);
        }
        const uint64_t span = static_cast<uint64_t>(c.units) * RGFX_CONTEXT_VA_UNIT;
        if (!span_asked && span < RGFX_CONTEXT_VA_SPAN) return kIOReturnBadArgument;
        out[0] = c.context;
        out[1] = static_cast<uint64_t>(c.context) << RGFX_CONTEXT_OBJ_ID_SHIFT;
        out[2] = rgfxContextBase(c.first_unit);
        out[3] = 0;
        out[4] = size_;
        if (span_asked) out[5] = span;
        return kIOReturnSuccess;
      }
      case kRgfxAccelMethodResourceIds: {
        if (n_out != 1 && n_out != 2) return kIOReturnBadArgument;
        RgfxIdGrant g;
        {
          std::lock_guard<std::mutex> hold(lock_);
          if (!c.has_context) return kIOReturnBadArgument;
          g = rgfxIdChunkGrant(id_owners_, word, &c);
        }
        if (g.first < 0) {
          say("context %u: every resource-id chunk is held", c.context);
          return kIOReturnNoResources;
        }
        RgfxResourceIdChunk grant = {};
        grant.header.type = g.type;
        grant.context = c.context;
        grant.chunk = g.chunk;
        post(bytes_of(grant));
        out[0] = g.firstId;
        if (n_out == 2) out[1] = static_cast<uint64_t>(g.units) * RGFX_RESOURCE_ID_SMALL_CHUNK;
        return kIOReturnSuccess;
      }
      case kRgfxAccelMethodAlloc: {
        if (n_in != 2 || n_out != 1) return kIOReturnBadArgument;
        const uint64_t size = in[0], align = std::max<uint64_t>(in[1], kPage);
        if (size == 0 || size > size_ || (align & (align - 1)) != 0 || align > size_)
          return kIOReturnBadArgument;
        const uint64_t bytes = (size + kPage - 1) & ~(kPage - 1);
        uint64_t offset = 0;
        BlockDeadline deadline{};
        {
          std::unique_lock<std::mutex> blocks(blocks_lock_);
          for (;;) {
            {
              std::lock_guard<std::mutex> hold(lock_);
              if (!c.has_context) return kIOReturnBadArgument;
              if (take_block(bytes, align, &offset, &c, deadline.through)) {
                c.blocks[offset] = bytes;
                break;
              }
            }
            if (!wait_for_blocks(blocks, deadline, &c, bytes, align)) {
              const uint64_t misses = ++c.block_misses;
              const uint64_t now = record_now_ns();
              if (misses == 1 || now - c.last_miss_log_ns >= 1000000000ull) {
                c.last_miss_log_ns = now;
                uint64_t left = 0, largest = 0;
                for (const auto& range : free_) {
                  left += range.second;
                  largest = std::max(largest, range.second);
                }
                blocks.unlock();
                say("context %u: no room for a block of %llu bytes (%llu misses, %llu KiB free, largest %llu KiB)",
                    c.context, (unsigned long long)bytes, (unsigned long long)misses,
                    (unsigned long long)(left >> 10), (unsigned long long)(largest >> 10));
              }
              return kIOReturnNoMemory;
            }
            blocks.unlock();
            const bool is_gone = gone();
            blocks.lock();
            if (is_gone) return kIOReturnAborted;
          }
        }
        RgfxBlockGrant grant = {};
        grant.header.type = RGFX_CMD_BLOCK_GRANT;
        grant.context = c.context;
        grant.offset = offset;
        grant.size = bytes;
        post(bytes_of(grant));
        out[0] = offset;
        rp.map_offset = offset;
        rp.map_size = bytes;
        return kIOReturnSuccess;
      }
      case kRgfxAccelMethodFree: {
        if (n_in != 1) return kIOReturnBadArgument;
        uint64_t bytes = 0;
        bool had_queue = false;
        {
          std::lock_guard<std::mutex> hold(lock_);
          auto it = c.blocks.find(in[0]);
          if (it == c.blocks.end()) return kIOReturnBadArgument;
          bytes = it->second;
          c.blocks.erase(it);
          auto in_block = [&](uint64_t at) { return at >= in[0] && at - in[0] < bytes; };
          auto rm = std::remove_if(c.queues.begin(), c.queues.end(), [&](const Queue& q) {
            return in_block(q.create.submit_offset) || in_block(q.create.complete_offset);
          });
          if (rm != c.queues.end()) {
            had_queue = true;
            c.queues.erase(rm, c.queues.end());
            queue_waiters_.removed();
          }
        }
        RgfxBlockRelease release = {};
        release.header.type = RGFX_CMD_BLOCK_RELEASE;
        release.context = c.context;
        release.offset = in[0];
        release.size = bytes;
        return_block(c, release, had_queue);
        return kIOReturnSuccess;
      }
      case kRgfxAccelMethodQueueCreate: {
        const bool flagged = n_in == 7;
        if ((n_in != 6 && !flagged) || n_out != (flagged ? 2u : 1u)) return kIOReturnBadArgument;
        if (flagged && in[6] > UINT32_MAX) return kIOReturnBadArgument;
        const uint32_t granted = flagged ? rgfxQueueFlagsGranted(static_cast<uint32_t>(in[6]), word) : 0;
        struct {
          RgfxQueueCreate create;
          RgfxQueueCreateFlags tail;
        } message = {};
        RgfxQueueCreate& open = message.create;
        open.header.type = RGFX_CMD_QUEUE_CREATE;
        open.obj_id = in[0];
        open.submit_offset = in[1];
        open.complete_offset = in[2];
        open.submit_data_size = static_cast<uint32_t>(in[3]);
        open.complete_data_size = static_cast<uint32_t>(in[4]);
        open.priority = static_cast<uint32_t>(in[5]);
        open.vector = RGFX_CONTROL_VECTOR;
        message.tail.flags = granted;
        {
          std::lock_guard<std::mutex> hold(lock_);
          if (!c.has_context || (open.obj_id >> RGFX_CONTEXT_OBJ_ID_SHIFT) != c.context ||
              !in_blocks(c, open.submit_offset, RGFX_RING_HEADER_SIZE + uint64_t{open.submit_data_size}) ||
              !in_blocks(c, open.complete_offset, RGFX_RING_HEADER_SIZE + uint64_t{open.complete_data_size}))
            return kIOReturnBadArgument;
          Queue q;
          q.create = open;
          q.last_producer = load64(region_ + open.complete_offset + kProducer);
          c.queues.push_back(q);
        }
        std::vector<uint8_t> reply;
        post(granted ? bytes_of(message) : bytes_of(open), RGFX_EVT_COMPLETE, &reply);
        const uint32_t status = status_of(reply);
        if (status != RGFX_STATUS_OK) {
          std::lock_guard<std::mutex> hold(lock_);
          auto it = std::find_if(c.queues.begin(), c.queues.end(),
                                 [&](const Queue& q) { return q.create.obj_id == open.obj_id; });
          if (it != c.queues.end()) {
            c.queues.erase(it);
            queue_waiters_.removed();
          }
        } else {
          apply_placement();
        }
        out[0] = status;
        if (flagged) out[1] = granted;
        return kIOReturnSuccess;
      }
      case kRgfxAccelMethodQueueDestroy:
        if (n_in != 1) return kIOReturnBadArgument;
        destroy_queue_if_tracked(c, in[0]);
        return kIOReturnSuccess;
      case kRgfxAccelMethodSubmit: {
        const uint64_t flags = n_in >= 1 ? in[0] : 0;
        const bool shared_asked = (flags & kRgfxSubmitShared) != 0;
        const bool defer_asked = (flags & kRgfxSubmitDeferred) != 0;
        const bool shaped = shared_asked
            ? (n_in == 1 + kRgfxSubmitKeyWords && n_out == 2 && !defer_asked)
            : (n_in <= 1 && n_out == 1);
        if (!shaped || (flags & ~uint64_t{kRgfxSubmitDeferred | kRgfxSubmitShared}) != 0)
          return kIOReturnBadArgument;
        const uint64_t size = rq.struct_in_size;
        if (size < sizeof(RgfxMsgHeader) + sizeof(uint64_t) || size % 8 || size > kLifecycleMessageMax)
          return kIOReturnBadArgument;
        uint32_t type = 0;
        uint64_t obj_id = 0;
        memcpy(&type, struct_in, sizeof type);
        memcpy(&obj_id, struct_in + sizeof(RgfxMsgHeader), sizeof obj_id);
        const bool pipeline = rgfxSubmitIsPipelineCreate(type);
        if (!c.has_context || !rgfxSubmitAdmitted(type) || (obj_id >> RGFX_CONTEXT_OBJ_ID_SHIFT) != c.context ||
            ((defer_asked || shared_asked) && !pipeline))
          return kIOReturnBadArgument;
        if (rgfxSubmitRoutesQueueDestroy(type) && destroy_queue_if_tracked(c, obj_id)) {
          out[0] = 0;
          return kIOReturnSuccess;
        }
        RgfxRegionSpan spans[kRgfxMaxRegionSpans];
        const int span_count = rgfxRegionSpans(type, struct_in, size, spans);
        if (span_count < 0) return kIOReturnBadArgument;
        {
          std::lock_guard<std::mutex> hold(lock_);
          for (int i = 0; i < span_count; i++)
            if (!in_blocks(c, spans[i].offset, spans[i].length)) return kIOReturnBadArgument;
        }
        if (type == RGFX_CMD_HEAP_TEXTURE_SIZE_AND_ALIGN && size == sizeof(RgfxHeapTextureSizeAndAlign)) {
          const SizeDescKey key = make_size_key(struct_in + offsetof(RgfxHeapTextureSizeAndAlign, desc));
          RgfxSizeAndAlign ans = {};
          bool answered = lookup_size_cache(key, &ans);
          if (!answered &&
              rvg_graphics_device_heap_texture_size(device_, struct_in, size,
                                                    reinterpret_cast<uint8_t*>(&ans), sizeof(ans)) == RVG_OK &&
              ans.header.type == RGFX_EVT_SIZE_AND_ALIGN) {
            ans.header.seqno = 0;
            if (ans.status == RGFX_STATUS_OK) store_size_cache(key, ans);
            answered = true;
          }
          if (answered) {
            ans.header.seqno = 0;
            const auto* raw = reinterpret_cast<const uint8_t*>(&ans);
            const size_t n = std::min<size_t>({sizeof(ans), rq.struct_out_max, kLifecycleReplyMax});
            out[0] = 0;
            struct_out.assign(raw, raw + n);
            return kIOReturnSuccess;
          }
        }
        uint64_t refusal_key = 0;
        if (!defer_asked && pipeline &&
            pipeline_refusal_key(type, struct_in, size, &refusal_key)) {
          std::vector<uint8_t> cached;
          {
            std::lock_guard<std::mutex> hold(lock_);
            auto it = refused_pipelines_.find(refusal_key);
            if (it != refused_pipelines_.end()) {
              if (std::chrono::steady_clock::now() - it->second.at < kRefusalCacheTtl) {
                cached = it->second.reply;
                if (g_verbose) c.refusal_cache_hits++;
              } else {
                refused_pipelines_.erase(it);
              }
            }
          }
          if (cached.size() >= sizeof(RgfxPipelineReflection)) {
            uint64_t seqno;
            {
              std::lock_guard<std::mutex> posting(post_lock_);
              seqno = ++seqno_;
            }
            RgfxPipelineReflection refl;
            memcpy(&refl, cached.data(), sizeof refl);
            refl.header.seqno = seqno;
            refl.obj_id = obj_id;
            memcpy(cached.data(), &refl, sizeof refl);
            out[0] = seqno;
            if (shared_asked) out[1] = 0;
            const size_t n = std::min<size_t>({cached.size(), rq.struct_out_max, kLifecycleReplyMax});
            struct_out.assign(cached.begin(), cached.begin() + static_cast<ptrdiff_t>(n));
            return kIOReturnSuccess;
          }
        }
        uint32_t reply_type = 0;
        if (rgfxSubmitIsPipelineCreate(type))
          reply_type = RGFX_EVT_PIPELINE_REFLECTION;
        else if (type == RGFX_CMD_HEAP_TEXTURE_SIZE_AND_ALIGN)
          reply_type = RGFX_EVT_SIZE_AND_ALIGN;
        else if (type == RGFX_CMD_SAMPLER_CREATE)
          reply_type = RGFX_EVT_SAMPLER_STATE;
        else if (type == RGFX_CMD_ICB_CREATE)
          reply_type = RGFX_EVT_ICB_STATE;
        else if (type == RGFX_CMD_RATE_MAP_CREATE || type == RGFX_CMD_RATE_MAP_RESET)
          reply_type = RGFX_EVT_RATE_MAP_STATE;
        else if (type == RGFX_CMD_RATE_MAP_QUERY)
          reply_type = RGFX_EVT_RATE_MAP_ANSWER;
        else if (type == RGFX_CMD_FUNCTION_HANDLE_CREATE || type == RGFX_CMD_FUNCTION_TABLE_CREATE)
          reply_type = RGFX_EVT_FUNCTION_POINTER_STATE;
        else if (type == RGFX_CMD_LIBRARY_CREATE || type == RGFX_CMD_LIBRARY_LOOKUP ||
                 type == RGFX_CMD_ARGUMENT_LAYOUT || type == RGFX_CMD_DYNAMIC_LIBRARY_CREATE ||
                 type == RGFX_CMD_PAGES_BUFFER_ADDRESS ||
                 (type == RGFX_CMD_LIBRARY_FROM_REGION && last_library_chunk(struct_in, size)))
          reply_type = RGFX_EVT_COMPLETE;
        if (g_trace || (g_trace_pipelines && pipeline)) note_texture(struct_in, size);
        if (g_verbose) {
          std::lock_guard<std::mutex> hold(lock_);
          c.submits_noted[type]++;
        }
        std::vector<uint8_t> reply;
        uint64_t seqno = 0;
        if (type == RGFX_CMD_TEXTURE_FROM_IOSURFACE && size >= sizeof(RgfxTextureFromIOSurface)) {
          RgfxTextureFromIOSurface texture;
          memcpy(&texture, struct_in, sizeof texture);
          constexpr uint32_t kShaderRead = 1;
          if (texture.desc.usage == kShaderRead && !wait_for_surface_writers(c, texture.iosurface_id, gone))
            return kIOReturnAborted;
        }
        bool deferred = false, shared_hit = false;
        RgfxPipelineReflection kept = {};
        uint8_t shared_key[kRgfxSubmitKeyWords * sizeof(uint64_t)] = {};
        if (shared_asked) memcpy(shared_key, &in[1], sizeof shared_key);
        bool found_shared = false;
        if (shared_asked && shared_pipelines_) {
          std::lock_guard<std::mutex> hold(lock_);
          found_shared = shared_pipelines_->find(shared_key, 0, obj_id, &kept);
        }
        int32_t r = kIOReturnSuccess;
        if (defer_asked || found_shared) {
          r = post_deferred(c.context, {struct_in, size}, &seqno, shared_asked ? shared_key : nullptr);
          deferred = (r == kIOReturnSuccess);
          if (r == kIOReturnNoResources) r = kIOReturnSuccess;
          if (deferred && shared_asked) {
            shared_hit = true;
            kept.header.seqno = seqno;
            const auto bytes = bytes_of(kept);
            reply.assign(bytes.data, bytes.data + bytes.size);
          }
        }
        if (!deferred && r == kIOReturnSuccess) {
          r = post({struct_in, size}, reply_type, &reply, &seqno, gone, false, 0, &c.closed);
          if (r == kIOReturnSuccess && pipeline && shared_pipelines_) {
            std::lock_guard<std::mutex> hold(lock_);
            shared_pipelines_->learn(reply.data(), static_cast<uint32_t>(reply.size()));
          }
        }
        bool closed_since;
        {
          std::lock_guard<std::mutex> hold(lock_);
          closed_since = c.closed;
        }
        const bool posted = (r == kIOReturnSuccess || r == kIOReturnAborted);
        if (rgfxSubmitDestroysBehind(type, posted, r == kIOReturnAborted, closed_since)) {
          RgfxObjectDestroy destroy = {};
          destroy.header.type = RGFX_CMD_OBJECT_DESTROY;
          destroy.obj_id = obj_id;
          post(bytes_of(destroy));
        }
        if (deferred && closed_since) {
          std::lock_guard<std::mutex> hold(lock_);
          deferred_answers_.forget(seqno);
        }
        if (!deferred && reply_type == RGFX_EVT_PIPELINE_REFLECTION && r == kIOReturnSuccess) {
          RgfxPipelineReflection reflection = {};
          if (reply.size() >= sizeof reflection) {
            memcpy(&reflection, reply.data(), sizeof reflection);
            if (reflection.status != RGFX_PIPELINE_OK) {
              pipeline_refused(c.name, type, struct_in, size, reflection.status);
              if (refusal_key) {
                std::lock_guard<std::mutex> hold(lock_);
                const auto now = std::chrono::steady_clock::now();
                if (refused_pipelines_.size() >= 512) {
                  for (auto it = refused_pipelines_.begin(); it != refused_pipelines_.end();)
                    it = (now - it->second.at >= kRefusalCacheTtl) ? refused_pipelines_.erase(it) : ++it;
                  if (refused_pipelines_.size() >= 512) refused_pipelines_.clear();
                }
                refused_pipelines_[refusal_key] = {reply, now};
              }
            }
          }
        }
        if (r != kIOReturnSuccess) return r;
        if (type == RGFX_CMD_HEAP_TEXTURE_SIZE_AND_ALIGN && size == sizeof(RgfxHeapTextureSizeAndAlign) &&
            reply.size() >= sizeof(RgfxSizeAndAlign)) {
          RgfxSizeAndAlign ans = {};
          memcpy(&ans, reply.data(), sizeof(ans));
          if (ans.header.type == RGFX_EVT_SIZE_AND_ALIGN && ans.status == RGFX_STATUS_OK) {
            ans.header.seqno = 0;
            store_size_cache(make_size_key(struct_in + offsetof(RgfxHeapTextureSizeAndAlign, desc)), ans);
          }
        }
        out[0] = seqno;
        if (shared_asked) out[1] = shared_hit ? 1 : 0;
        const size_t n = std::min<size_t>({reply.size(), rq.struct_out_max, kLifecycleReplyMax});
        struct_out.assign(reply.begin(), reply.begin() + static_cast<ptrdiff_t>(n));
        return kIOReturnSuccess;
      }
      case kRgfxAccelMethodTakeAnswers: {
        if (!c.has_context || n_in != 1 || n_out != 1 || rq.struct_out_max == 0)
          return kIOReturnBadArgument;
        const uint64_t wait_for = in[0];
        const uint32_t cap = static_cast<uint32_t>(std::min<uint64_t>(rq.struct_out_max, gpulink::kStructMax));
        std::unique_lock<std::mutex> hold(lock_);
        constexpr auto kPeerCheck = std::chrono::milliseconds(200);
        auto next_check = std::chrono::steady_clock::now() + kPeerCheck;
        while (wait_for != 0 && !c.closed &&
               deferred_answers_.state(c.context, wait_for) == DeferredAnswers::kWaiting) {
          if (peer && !peer->fallback.load(std::memory_order_acquire)) {
            if (peer->gone.load(std::memory_order_acquire)) break;
            deferred_changed_.wait(hold);
            continue;
          }
          deferred_changed_.wait_until(hold, next_check);
          if (c.closed || deferred_answers_.state(c.context, wait_for) != DeferredAnswers::kWaiting)
            break;
          if (std::chrono::steady_clock::now() >= next_check) {
            hold.unlock();
            const bool is_gone = peer_gone(fd);
            hold.lock();
            next_check = std::chrono::steady_clock::now() + kPeerCheck;
            if (is_gone) break;
          }
        }
        struct_out.resize(cap);
        uint32_t count = 0;
        const uint32_t used = deferred_answers_.take(c.context, struct_out.data(), cap, &count);
        struct_out.resize(used);
        out[0] = count;
        return kIOReturnSuccess;
      }
      case kRgfxAccelMethodSubmitBatch: {
        const bool publishes = n_in == 3;
        const uint64_t size = rq.struct_in_size;
        if (!c.has_context || (n_in != 0 && !publishes) || n_out != (publishes ? 2u : 1u) || size == 0 ||
            size > kRgfxSubmitBatchBytes || (publishes && (in[2] & ~uint64_t{kRgfxPublishFlags}) != 0))
          return kIOReturnBadArgument;
        auto header_at = [&](uint64_t at) {
          RgfxMsgHeader h;
          memcpy(&h, struct_in + at, sizeof h);
          return h;
        };
        auto obj_at = [&](uint64_t at) {
          uint64_t obj_id = 0;
          memcpy(&obj_id, struct_in + at + sizeof(RgfxMsgHeader), sizeof obj_id);
          return obj_id;
        };
        uint32_t count = 0;
        for (uint64_t at = 0; at < size; count++) {
          if (size - at < sizeof(RgfxMsgHeader) + sizeof(uint64_t)) return kIOReturnBadArgument;
          const RgfxMsgHeader h = header_at(at);
          if (h.size == 0 || h.size != rgfxSubmitBatchSize(h.type) || h.size > size - at)
            return kIOReturnBadArgument;
          if ((obj_at(at) >> RGFX_CONTEXT_OBJ_ID_SHIFT) != c.context) return kIOReturnBadArgument;
          at += h.size;
        }
        if (g_trace)
          for (uint64_t at = 0; at < size; at += header_at(at).size) note_texture(struct_in + at, header_at(at).size);
        auto queue_listed = [&](uint64_t obj_id) {
          std::lock_guard<std::mutex> hold(lock_);
          return std::any_of(c.queues.begin(), c.queues.end(),
                             [&](const Queue& q) { return q.create.obj_id == obj_id; });
        };
        uint64_t from_at = 0, at = 0;
        for (uint32_t i = 0, from = 0; i <= count; i++) {
          if (i < count && !(rgfxSubmitRoutesQueueDestroy(header_at(at).type) && queue_listed(obj_at(at)))) {
            at += header_at(at).size;
            continue;
          }
          if (i > from) post_run(struct_in + from_at, i - from);
          if (i < count) {
            if (!destroy_queue_if_tracked(c, obj_at(at))) post_run(struct_in + at, 1);
            at += header_at(at).size;
          }
          from = i + 1;
          from_at = at;
        }
        if (c.closed.load()) {
          at = 0;
          for (uint32_t i = 0; i < count; i++) {
            if (rgfxSubmitDestroysBehind(header_at(at).type, true, false, true)) {
              RgfxObjectDestroy destroy = {};
              destroy.header.type = RGFX_CMD_OBJECT_DESTROY;
              destroy.obj_id = obj_at(at);
              post(bytes_of(destroy));
            }
            at += header_at(at).size;
          }
        }
        if (publishes) {
          struct Ring {
            volatile uint8_t* header;
            void storeProducer(uint64_t producer) { store64(header + kProducer, producer); }
            void fullFence() { __atomic_thread_fence(__ATOMIC_SEQ_CST); }
            uint32_t consumerIdle() { return load32(header + kConsumerIdle); }
          };
          bool kept = false, rings = false;
          uint32_t word = 0;
          {
            std::lock_guard<std::mutex> hold(lock_);
            auto it = std::find_if(c.queues.begin(), c.queues.end(),
                                   [&](const Queue& q) { return q.create.obj_id == in[0]; });
            if (it != c.queues.end() && it->create.submit_offset <= UINT32_MAX) {
              Ring ring = {region_ + it->create.submit_offset};
              kept = true;
              rings = rgfxQueuePublish(ring, static_cast<uint32_t>(it->create.submit_offset), in[1], in[2], &word);
            }
          }
          const double before = g_trace ? trace_now_ms() : 0;
          if (rings) write_reg(RGFX_REG_DOORBELL, word);
          if (g_trace)
            say("pub %s: producer %llu flags %llu rung %d at %.2f, write took %.2f", c.name.c_str(),
                (unsigned long long)in[1], (unsigned long long)in[2], rings, before, trace_now_ms() - before);
          out[1] = kept ? 1 : 0;
        }
        out[0] = count;
        return kIOReturnSuccess;
      }
      case kRgfxAccelMethodDoorbell: {
        if (n_in != 1 || in[0] > UINT32_MAX) return kIOReturnBadArgument;
        if (in[0] == RGFX_CONTROL_RING_ID) return kIOReturnBadArgument;
        if (g_trace) say("bell %s: %llu at %.2f", c.name.c_str(), (unsigned long long)in[0], trace_now_ms());
        write_reg(RGFX_REG_DOORBELL, static_cast<uint32_t>(in[0]));
        return kIOReturnSuccess;
      }
      case kRgfxAccelMethodWaitCompletions: {
        if ((n_in != 1 && n_in != 2) || n_out != 1) return kIOReturnBadArgument;
        std::unique_lock<std::mutex> hold(lock_);
        constexpr auto kPeerCheck = std::chrono::milliseconds(200);
        auto next_check = std::chrono::steady_clock::now() + kPeerCheck;
        while (c.wakes == in[0] && !c.closed) {
          if (peer && !peer->fallback.load(std::memory_order_acquire)) {
            if (peer->gone.load(std::memory_order_acquire)) break;
            c.wakes_changed.wait(hold);
            continue;
          }
          c.wakes_changed.wait_until(hold, next_check);
          if (c.wakes != in[0] || c.closed) break;
          if (std::chrono::steady_clock::now() >= next_check) {
            hold.unlock();
            const bool is_gone = peer_gone(fd);
            hold.lock();
            next_check = std::chrono::steady_clock::now() + kPeerCheck;
            if (is_gone) break;
          }
        }
        out[0] = c.wakes;
        if (c.closed) return kIOReturnNotOpen;
        return c.wakes == in[0] ? kIOReturnAborted : kIOReturnSuccess;
      }
      case kRgfxAccelMethodSurfaceBlock:
        if (n_in != 8 || n_out != 5) return kIOReturnUnsupported;
        return surface_block(c, in, struct_in, rq.struct_in_size, rp, gone);
      case kRgfxAccelMethodSurfaceBlockRelease:
        if (n_in != 1) return kIOReturnBadArgument;
        return surface_let_go(c, in[0]);
      case kRgfxAccelMethodSurfaceWrites: {
        uint64_t words[3] = {};
        if (rq.struct_in_size < sizeof words || rq.struct_in_size % 8) return kIOReturnBadArgument;
        memcpy(words, struct_in, sizeof words);
        if (words[2] > (rq.struct_in_size - sizeof words) / 16) return kIOReturnBadArgument;
        std::lock_guard<std::mutex> hold(surface_lock_);
        for (uint64_t i = 0; i < words[2]; ++i) {
          uint64_t pair[2];
          memcpy(pair, struct_in + sizeof words + i * 16, sizeof pair);
          auto it = surfaces_.find(static_cast<uint32_t>(pair[1]));
          if (it == surfaces_.end() || it->second.offset != pair[0]) continue;
          it->second.written = true;
          surface_writes_.add(it->second.writes, words[0], words[1]);
        }
        return kIOReturnSuccess;
      }
      case kRgfxAccelMethodSurfaceRetire: {
        if (n_in != 2) return kIOReturnBadArgument;
        std::lock_guard<std::mutex> hold(surface_lock_);
        surface_writes_.retire(in[0], in[1]);
        if (surface_retire_waiters_) surface_changed_.notify_all();
        return kIOReturnSuccess;
      }
      default:
        return kIOReturnUnsupported;
    }
  }

  template <typename Gone>
  int32_t event_call(Client& c, const gpulink::Request& rq, gpulink::Reply& rp, Gone gone) {
    const bool exporting = rq.op == gpulink::kEventExport;
    if (rq.scalars_in != 4 || rq.scalars_out != (exporting ? 1u : 2u)) return kIOReturnBadArgument;
    const uint64_t name = rq.in[0], ctx = rq.in[1], event = rq.in[2], listen = rq.in[3];
    if (!rgfxPortIdsInContext(ctx, event, listen)) return kIOReturnBadArgument;
    {
      std::lock_guard<std::mutex> hold(lock_);
      if (!c.has_context || c.context != ctx ||
          std::none_of(c.queues.begin(), c.queues.end(),
                       [&](const Queue& q) { return q.create.obj_id == listen; }))
        return kIOReturnBadArgument;
      auto it = events_.find(name);
      if (it == events_.end()) return kIOReturnBadArgument;
      if (exporting) {
        if (it->second.exported || it->second.exporting) return kIOReturnExclusiveAccess;
        it->second.exporting = true;
      } else if (!it->second.exported) {
        return kIOReturnNotReady;
      }
    }
    std::vector<uint8_t> reply;
    if (exporting) {
      const int32_t r = post(bytes_of(rgfxSharedEventNameMessage(event, name, listen)),
                             RGFX_EVT_COMPLETE, &reply, nullptr, gone);
      const uint32_t status = r == kIOReturnSuccess ? status_of(reply) : uint32_t{RGFX_STATUS_REFUSED};
      const bool named = r == kIOReturnSuccess && status == RGFX_STATUS_OK;
      {
        std::lock_guard<std::mutex> hold(lock_);
        auto it = events_.find(name);
        if (it != events_.end()) {
          it->second.exporting = false;
          it->second.exported = named;
        }
      }
      if (!named) post(bytes_of(rgfxSharedEventUnnameMessage(name)));
      VERBOSE("context %u: event %#llx is port %llu's (status %u)", c.context,
              (unsigned long long)event, (unsigned long long)name, status);
      rp.out[0] = status;
      return r;
    }
    const int32_t r = post(bytes_of(rgfxSharedEventImportMessage(event, name, listen)),
                           RGFX_EVT_SHARED_EVENT_VALUE, &reply, nullptr, gone);
    if (r == kIOReturnAborted) {
      RgfxObjectDestroy destroy = {};
      destroy.header.type = RGFX_CMD_OBJECT_DESTROY;
      destroy.obj_id = event;
      post(bytes_of(destroy));
    }
    if (r != kIOReturnSuccess) return r;
    RgfxSharedEventValue answer = {};
    if (reply.size() < sizeof answer) return kIOReturnInternalError;
    memcpy(&answer, reply.data(), sizeof answer);
    rp.out[0] = answer.status;
    rp.out[1] = answer.value;
    return kIOReturnSuccess;
  }

  void event_unname(uint64_t name) {
    if (display_out_) display_out_->begin_unname(name);
    EventPort e;
    bool found = false;
    {
      std::lock_guard<std::mutex> hold(lock_);
      auto it = events_.find(name);
      if (it != events_.end()) {
        found = true;
        e = it->second;
        display_events_.unlink(it->second);
        events_.erase(it);
        events_changed_.notify_all();
      }
    }
    if (display_out_) display_out_->end_unname(name);
    if (!found) return;
    if (!e.display_obj && !e.exported && !e.exporting) return;
    std::lock_guard<std::mutex> display(display_lock_);
    if (e.display_obj) {
      RgfxObjectDestroy destroy = {};
      destroy.header.type = RGFX_CMD_OBJECT_DESTROY;
      destroy.obj_id = e.display_obj;
      post(bytes_of(destroy));
    }
    if (e.exported || e.exporting) post(bytes_of(rgfxSharedEventUnnameMessage(name)));
  }

  static double trace_now_ms() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
  }

  void note_texture(const uint8_t* message, uint64_t size) {
    RgfxMsgHeader h;
    memcpy(&h, message, sizeof h);
    uint64_t obj_id = 0;
    memcpy(&obj_id, message + sizeof h, sizeof obj_id);
    std::pair<uint32_t, uint32_t> wh = {0, 0};
    uint32_t format = 0;
    auto place = [&](uint64_t id, uint64_t at) {
      std::lock_guard<std::mutex> hold(trace_lock_);
      if (where_.size() > 200000) where_.clear();
      where_[id] = at;
    };
    auto placed = [&](uint64_t id, uint64_t* at) {
      std::lock_guard<std::mutex> hold(trace_lock_);
      auto it = where_.find(id);
      if (it != where_.end()) *at = it->second;
      return it != where_.end();
    };
    if (h.type == RGFX_CMD_HEAP_OVER_HOST_MEMORY && size >= sizeof(RgfxHeapOverHostMemory)) {
      RgfxHeapOverHostMemory m;
      memcpy(&m, message, sizeof m);
      return place(obj_id, m.region_offset);
    } else if (h.type == RGFX_CMD_HEAP_OVER_PAGES && size >= sizeof(RgfxHeapOverPages)) {
      RgfxHeapOverPages m;
      memcpy(&m, message, sizeof m);
      return place(obj_id, m.block_offset);
    } else if (h.type == RGFX_CMD_BUFFER_OVER_HOST_MEMORY && size >= sizeof(RgfxBufferOverHostMemory)) {
      RgfxBufferOverHostMemory m;
      memcpy(&m, message, sizeof m);
      return place(obj_id, m.region_offset);
    } else if (h.type == RGFX_CMD_BUFFER_OVER_PAGES && size >= sizeof(RgfxBufferOverPages)) {
      RgfxBufferOverPages m;
      memcpy(&m, message, sizeof m);
      return place(obj_id, m.block_offset + m.offset);
    } else if (h.type == RGFX_CMD_BUFFER_AT_OFFSET && size >= sizeof(RgfxBufferAtOffset)) {
      RgfxBufferAtOffset m;
      memcpy(&m, message, sizeof m);
      uint64_t heap = 0;
      if (placed(m.heap_obj_id, &heap)) place(obj_id, heap + m.offset);
      return;
    } else if (h.type == RGFX_CMD_BUFFER_MANAGED_AT_OFFSET && size >= sizeof(RgfxBufferManagedAtOffset)) {
      RgfxBufferManagedAtOffset m;
      memcpy(&m, message, sizeof m);
      uint64_t heap = 0;
      if (placed(m.heap_obj_id, &heap)) place(obj_id, heap + m.offset);
      return;
    }
    char kind = 0;
    bool memoryless = false;
    if (h.type == RGFX_CMD_TEXTURE_CREATE && size >= sizeof(RgfxTextureCreate)) {
      RgfxTextureCreate m;
      memcpy(&m, message, sizeof m);
      wh = {m.desc.width, m.desc.height};
      format = m.desc.pixel_format;
      kind = m.heap_obj_id ? 'h' : 'p';
      memoryless = ((m.desc.options >> 4) & 0xf) == 3;
    } else if (h.type == RGFX_CMD_TEXTURE_FROM_IOSURFACE && size >= sizeof(RgfxTextureFromIOSurface)) {
      RgfxTextureFromIOSurface m;
      memcpy(&m, message, sizeof m);
      wh = {m.desc.width, m.desc.height};
      format = m.desc.pixel_format;
      kind = 'i';
    } else if (h.type == RGFX_CMD_MANAGED_TEXTURE_CREATE && size >= sizeof(RgfxManagedTextureCreate)) {
      RgfxManagedTextureCreate m;
      memcpy(&m, message, sizeof m);
      wh = {m.desc.width, m.desc.height};
      format = m.desc.pixel_format;
      kind = 'm';
    } else if (h.type == RGFX_CMD_TEXTURE_FROM_BUFFER && size >= sizeof(RgfxTextureFromBuffer)) {
      RgfxTextureFromBuffer m;
      memcpy(&m, message, sizeof m);
      wh = {m.desc.width, m.desc.height};
      format = m.desc.pixel_format;
      kind = 'b';
    } else if (h.type == RGFX_CMD_LINEAR_TEXTURE_FROM_BUFFER && size >= sizeof(RgfxLinearTextureFromBuffer)) {
      RgfxLinearTextureFromBuffer m;
      memcpy(&m, message, sizeof m);
      wh = {m.desc.width, m.desc.height};
      format = m.desc.pixel_format;
      kind = 'l';
    } else if (h.type == RGFX_CMD_SHARED_TEXTURE_CREATE && size >= sizeof(RgfxSharedTextureCreate)) {
      RgfxSharedTextureCreate m;
      memcpy(&m, message, sizeof m);
      wh = {m.desc.width, m.desc.height};
      format = m.desc.pixel_format;
      kind = 's';
    } else if (h.type == RGFX_CMD_SHARED_TEXTURE_IMPORT && size >= sizeof(RgfxSharedTextureImport)) {
      kind = 'x';
    } else if (h.type == RGFX_CMD_COMPUTE_PIPELINE_CREATE && size >= sizeof(RgfxComputePipelineCreate)) {
      RgfxComputePipelineCreate m;
      memcpy(&m, message, sizeof m);
      if (m.name_offset > size || m.name_len > size - m.name_offset) return;
      if (g_trace_pipelines)
        say("pipeline 0x%llx compute %.*s", (unsigned long long)obj_id, (int)m.name_len, message + m.name_offset);
      if (!g_trace) return;
      std::lock_guard<std::mutex> hold(trace_lock_);
      if (names_.size() > 20000) names_.clear();
      names_[obj_id] = std::string(reinterpret_cast<const char*>(message) + m.name_offset, m.name_len);
      return;
    } else if (h.type == RGFX_CMD_RENDER_PIPELINE_CREATE && size >= sizeof(RgfxRenderPipelineCreate)) {
      RgfxRenderPipelineCreate m;
      memcpy(&m, message, sizeof m);
      if (m.fragment_name_offset > size || m.fragment_name_len > size - m.fragment_name_offset) return;
      if (g_trace_pipelines) {
        if (m.vertex_name_offset > size || m.vertex_name_len > size - m.vertex_name_offset) return;
        say("pipeline 0x%llx vertex %.*s fragment %.*s", (unsigned long long)obj_id,
            (int)m.vertex_name_len, message + m.vertex_name_offset,
            (int)m.fragment_name_len, message + m.fragment_name_offset);
      }
      if (!g_trace) return;
      std::lock_guard<std::mutex> hold(trace_lock_);
      if (names_.size() > 20000) names_.clear();
      names_[obj_id] = std::string(reinterpret_cast<const char*>(message) + m.fragment_name_offset, m.fragment_name_len);
      return;
    } else if (h.type == RGFX_CMD_TEXTURE_VIEW && size >= sizeof(RgfxTextureView)) {
      RgfxTextureView m;
      memcpy(&m, message, sizeof m);
      std::lock_guard<std::mutex> hold(trace_lock_);
      auto it = sizes_.find(m.parent_obj_id);
      if (it != sizes_.end()) sizes_[obj_id] = it->second;
      formats_[obj_id] = m.pixel_format;
      kinds_[obj_id] = 'v';
      return;
    } else {
      return;
    }
    std::lock_guard<std::mutex> hold(trace_lock_);
    if (sizes_.size() > 200000) sizes_.clear(), formats_.clear(), kinds_.clear();
    sizes_[obj_id] = wh;
    formats_[obj_id] = format;
    kinds_[obj_id] = memoryless ? static_cast<char>(toupper(kind)) : kind;
  }

  bool note_completed(Client& c, Queue& q, volatile uint8_t* complete, uint64_t producer,
                      std::vector<std::string>* deferred_logs) {
    const uint64_t data = q.create.complete_data_size;
    if (!data || producer - q.last_producer > data) return false;
    bool moved = false;
    for (uint64_t at = q.last_producer; at + 8 <= producer;) {
      uint32_t words[2];
      memcpy(words, const_cast<uint8_t*>(complete + RGFX_RING_HEADER_SIZE + at % data), sizeof words);
      if (words[1] < 8 || words[1] % 8 || words[1] > data - at % data) break;
      if (g_trace && words[1] >= sizeof(RgfxMsgHeader)) {
        RgfxMsgHeader h;
        memcpy(&h, const_cast<uint8_t*>(complete + RGFX_RING_HEADER_SIZE + at % data), sizeof h);
        deferred_logs->push_back(format_log(
            "rec %s: seq %llu %s at %.2f", c.name.c_str(), (unsigned long long)h.seqno,
            words[0] == RGFX_EVT_CB_COMPLETE ? "complete" : words[0] == RGFX_EVT_CB_SUBMITTED ? "submitted" :
            words[0] == RGFX_EVT_CB_SCHEDULED ? "scheduled" : "other", trace_now_ms()));
      }
      if (words[0] == RGFX_EVT_CB_COMPLETE && words[1] >= sizeof(RgfxMsgHeader)) {
        RgfxMsgHeader h;
        memcpy(&h, const_cast<uint8_t*>(complete + RGFX_RING_HEADER_SIZE + at % data), sizeof h);
        if (h.seqno > q.completed) {
          q.completed = h.seqno;
          moved = true;
        }
        RgfxCbComplete done;
        if (g_verbose && words[1] >= sizeof done) {
          memcpy(&done, const_cast<uint8_t*>(complete + RGFX_RING_HEADER_SIZE + at % data), sizeof done);
          note_delivery(c, done.gpu_start_ns, done.gpu_end_ns, deferred_logs);
          note_gpu_time(c, done.gpu_start_ns, done.gpu_end_ns, deferred_logs);
          if (g_trace) {
            std::lock_guard<std::mutex> tracing(trace_lock_);
            if (!trace_base_ns_) trace_base_ns_ = done.gpu_start_ns;
            auto it = posted_text_.find({q.create.obj_id, h.seqno});
            deferred_logs->push_back(format_log(
                "cb %s: seq %llu from %.1f ms ran %.1f ms:%s", c.name.c_str(), (unsigned long long)h.seqno,
                (static_cast<double>(done.gpu_start_ns) - static_cast<double>(trace_base_ns_)) / 1e6,
                (done.gpu_end_ns - done.gpu_start_ns) / 1e6, it != posted_text_.end() ? it->second.c_str() : " ?"));
            if (it != posted_text_.end()) posted_text_.erase(it);
            if (posted_text_.size() > 4096) posted_text_.clear();
          }
        }
      }
      at += words[1];
    }
    return moved;
  }

  void note_posted(Client& c, Queue& q) {
    if (g_trace) scan_posted<true>(c, q);
    else scan_posted<false>(c, q);
  }

  template <bool trace>
  void scan_posted(Client& c, Queue& q) {
    const bool trace_draws = trace && g_trace_draws;
    volatile uint8_t* ring = region_ + q.create.submit_offset;
    const uint64_t data = q.create.submit_data_size;
    const uint64_t producer = load64(ring + kProducer);
    if (!data || !q.posted_seen || producer - q.posted_seen > data) {
      q.posted_seen = producer;
      return;
    }
    static constexpr size_t kPostedScratchCap = 256u << 10;
    for (uint64_t at = q.posted_seen; at + 8 <= producer;) {
      const uint8_t* entry = const_cast<uint8_t*>(ring + RGFX_RING_HEADER_SIZE + at % data);
      uint32_t words[2];
      memcpy(words, entry, sizeof words);
      if (words[1] < 8 || words[1] % 8 || words[1] > data - at % data || words[1] > producer - at) break;
      const uint8_t* bytes = nullptr;
      size_t length = 0;
      uint64_t seqno = 0;
      if (words[0] == RGFX_CMD_COMMAND_BUFFER && words[1] >= sizeof(RgfxCommandBuffer)) {
        bytes = entry;
        length = words[1];
      } else if (words[0] == RGFX_CMD_COMMAND_BUFFER_IN_REGION && words[1] >= sizeof(RgfxCommandBufferInRegion)) {
        RgfxCommandBufferInRegion ref;
        memcpy(&ref, entry, sizeof ref);
        seqno = ref.header.seqno;
        if (ref.byte_length >= sizeof(RgfxCommandBuffer) && ref.byte_length <= (64u << 20) &&
            ref.region_offset <= size_ && ref.byte_length <= size_ - ref.region_offset) {
          bytes = const_cast<uint8_t*>(region_ + ref.region_offset);
          length = ref.byte_length;
        }
      }
      if (bytes) {
        std::vector<uint8_t> large_record;
        auto& record = length <= kPostedScratchCap ? posted_scratch_ : large_record;
        if constexpr (trace) {
          record.resize(length);
          memcpy(record.data(), bytes, length);
          bytes = record.data();
          if (words[0] == RGFX_CMD_COMMAND_BUFFER) {
            RgfxMsgHeader mh;
            memcpy(&mh, bytes, sizeof mh);
            seqno = mh.seqno;
          }
        }
        ++c.posted_buffers;
        c.posted_bytes += length;
        std::string text;
        std::string kernel;
        uint32_t pass_draws = 0;
        bool in_pass = false;
        uint32_t pipeline_draws = 0;
        auto end_pass = [&] {
          if (in_pass) text += ":" + std::to_string(pass_draws) + "d";
          in_pass = false, pass_draws = 0, pipeline_draws = 0;
        };
        for (uint64_t o = sizeof(RgfxCommandBuffer); o + sizeof(RgfxOpHeader) <= length;) {
          RgfxOpHeader h;
          memcpy(&h, bytes + o, sizeof h);
          if (h.len < sizeof h || h.len % 8 || h.len > length - o) break;
          if (h.tag == 1) {
            ++c.passes;
            if constexpr (trace) {
              end_pass();
              in_pass = true;
              RgfxRenderPassDesc desc = {};
              RgfxRenderPassColorAttachment color = {};
              if (h.len >= sizeof h + sizeof desc) memcpy(&desc, record.data() + o + sizeof h, sizeof desc);
              if (desc.color_count && h.len >= sizeof h + sizeof desc + sizeof color)
                memcpy(&color, record.data() + o + sizeof h + sizeof desc, sizeof color);
              std::pair<uint32_t, uint32_t> wh = {0, 0};
              uint32_t format = 0;
              char kind = '?';
              {
                std::lock_guard<std::mutex> tracing(trace_lock_);
                auto it = sizes_.find(color.texture_obj_id);
                if (it != sizes_.end()) wh = it->second;
                auto f = formats_.find(color.texture_obj_id);
                if (f != formats_.end()) format = f->second;
                auto k = kinds_.find(color.texture_obj_id);
                if (k != kinds_.end() && k->second) kind = k->second;
              }
              char one[96];
              if (trace_draws) {
                snprintf(one, sizeof one, " #%llx/f%u%c", (unsigned long long)(color.texture_obj_id & 0xffff), format, kind);
                text += one;
              }
              snprintf(one, sizeof one, "%sR%ux%u/%c%c%s", trace_draws ? "" : " ", wh.first, wh.second,
                       color.load_action == 1 ? 'L' : color.load_action == 2 ? 'C' : '-',
                       color.store_action == 1 ? 'S' : color.store_action == 0 ? '-' : 'r',
                       desc.depth.texture_obj_id || desc.stencil.texture_obj_id ? "+ds" : "");
              text += one;
              for (uint32_t i = 1; trace_draws && i < desc.color_count && i < 8; i++) {
                RgfxRenderPassColorAttachment more = {};
                if (h.len < sizeof h + sizeof desc + (i + 1) * sizeof more) break;
                memcpy(&more, record.data() + o + sizeof h + sizeof desc + i * sizeof more, sizeof more);
                if (!more.texture_obj_id) continue;
                std::lock_guard<std::mutex> tracing(trace_lock_);
                auto f = formats_.find(more.texture_obj_id);
                auto k = kinds_.find(more.texture_obj_id);
                snprintf(one, sizeof one, "+%u#%llx/f%u%c/%c%c", i, (unsigned long long)(more.texture_obj_id & 0xffff),
                         f != formats_.end() ? f->second : 0, k != kinds_.end() && k->second ? k->second : '?',
                         more.load_action == 1 ? 'L' : more.load_action == 2 ? 'C' : '-',
                         more.store_action == 1 ? 'S' : more.store_action == 0 ? '-' : 'r');
                text += one;
              }
            }
          } else if (h.tag == 2) {
            ++c.computes;
            if (trace) end_pass(), text += " C";
          } else if (h.tag == 3) {
            ++c.blits;
            if (trace) end_pass(), text += " B";
          } else if (trace && (h.tag == 5 || h.tag == 6) && h.len >= sizeof h + 16) {
            uint64_t body[2];
            memcpy(body, record.data() + o + sizeof h, sizeof body);
            char one[80];
            snprintf(one, sizeof one, " %s(%llx,%llu)", h.tag == 5 ? "signal" : "wait", (unsigned long long)body[0],
                     (unsigned long long)body[1]);
            end_pass(), text += one;
          } else if (trace_draws && h.tag == RGFX_OP_RENDER_SET_RENDER_PIPELINE_STATE && h.len >= sizeof h + 8) {
            uint64_t id;
            memcpy(&id, record.data() + o + sizeof h, sizeof id);
            std::lock_guard<std::mutex> tracing(trace_lock_);
            auto it = names_.find(id);
            if (pass_draws != pipeline_draws) text += "*" + std::to_string(pass_draws - pipeline_draws);
            pipeline_draws = pass_draws;
            text += " {" + (it != names_.end() ? it->second : std::string("?")) + "}";
          } else if (trace_draws && h.tag == RGFX_OP_RENDER_SET_FRAGMENT_TEXTURE && h.len >= sizeof h + 16) {
            uint64_t d[2];
            memcpy(d, record.data() + o + sizeof h, sizeof d);
            std::lock_guard<std::mutex> tracing(trace_lock_);
            auto it = sizes_.find(d[0]);
            auto f = formats_.find(d[0]);
            char one[96];
            auto k = kinds_.find(d[0]);
            snprintf(one, sizeof one, " t%llu=#%llx:%ux%u/f%u%c", (unsigned long long)d[1], (unsigned long long)(d[0] & 0xffff),
                     it != sizes_.end() ? it->second.first : 0, it != sizes_.end() ? it->second.second : 0,
                     f != formats_.end() ? f->second : 0, k != kinds_.end() && k->second ? k->second : '?');
            text += one;
          } else if (trace_draws && h.tag == RGFX_OP_RENDER_SET_SCISSOR_RECT && h.len >= sizeof h + 32) {
            uint64_t d[4];
            memcpy(d, record.data() + o + sizeof h, sizeof d);
            char one[96];
            snprintf(one, sizeof one, " s%llu,%llu+%llux%llu", (unsigned long long)d[0], (unsigned long long)d[1],
                     (unsigned long long)d[2], (unsigned long long)d[3]);
            text += one;
          } else if (trace && h.tag == RGFX_OP_COMPUTE_SET_COMPUTE_PIPELINE_STATE && h.len >= sizeof h + 8) {
            uint64_t id;
            memcpy(&id, record.data() + o + sizeof h, sizeof id);
            std::lock_guard<std::mutex> tracing(trace_lock_);
            auto it = names_.find(id);
            kernel = it != names_.end() ? it->second : std::string("?");
            text += "[" + kernel + "]";
          } else if (trace && h.tag == RGFX_OP_COMPUTE_SET_TEXTURE && h.len >= sizeof h + 16) {
            uint64_t id;
            memcpy(&id, record.data() + o + sizeof h, sizeof id);
            std::lock_guard<std::mutex> tracing(trace_lock_);
            auto it = sizes_.find(id);
            auto f = formats_.find(id);
            char one[64];
            snprintf(one, sizeof one, " t%ux%u/f%u", it != sizes_.end() ? it->second.first : 0,
                     it != sizes_.end() ? it->second.second : 0, f != formats_.end() ? f->second : 0);
            text += one;
            if (trace_draws) {
              snprintf(one, sizeof one, "#%llx", (unsigned long long)(id & 0xffff));
              text += one;
            }
          } else if (trace && h.tag == RGFX_OP_COMPUTE_SET_IMAGEBLOCK_WIDTH && h.len >= sizeof h + 16) {
            uint64_t d[2];
            memcpy(d, record.data() + o + sizeof h, sizeof d);
            text += " block" + std::to_string(d[0]) + "x" + std::to_string(d[1]);
          } else if (trace && h.tag == RGFX_OP_COMPUTE_SET_THREADGROUP_MEMORY_LENGTH && h.len >= sizeof h + 16) {
            uint64_t d[2];
            memcpy(d, record.data() + o + sizeof h, sizeof d);
            text += " mem" + std::to_string(d[0]);
          } else if (trace && h.tag == RGFX_OP_COMPUTE_SET_BUFFERS && h.len >= sizeof h + 16) {
            uint64_t d[2];
            memcpy(d, record.data() + o + sizeof h, sizeof d);
            for (uint64_t k = 0; k < d[1] && sizeof h + 16 + (k + 1) * 16 <= h.len; ++k) {
              uint64_t b[2];
              memcpy(b, record.data() + o + sizeof h + 16 + k * 16, sizeof b);
              std::lock_guard<std::mutex> tracing(trace_lock_);
              auto at = where_.find(b[0]);
              if (at == where_.end() || at->second + b[1] + 256 > size_ || shown_[kernel]++ >= 6) continue;
              uint32_t words[64];
              memcpy(words, const_cast<uint8_t*>(region_ + at->second + b[1]), sizeof words);
              std::string all;
              for (uint32_t w : words) {
                float f;
                memcpy(&f, &w, 4);
                char one[40];
                if (w == 0) snprintf(one, sizeof one, " 0");
                else if (w < 65536) snprintf(one, sizeof one, " #%u", w);
                else snprintf(one, sizeof one, " %.6g", f);
                all += one;
              }
              say("uniforms of %s at index %llu:%s", kernel.c_str(), (unsigned long long)(d[0] + k), all.c_str());
            }
          } else if (trace && (h.tag == RGFX_OP_COMPUTE_DISPATCH_THREADGROUPS || h.tag == RGFX_OP_COMPUTE_DISPATCH_THREADS) &&
                     h.len >= sizeof h + 48) {
            uint64_t d[6];
            memcpy(d, record.data() + o + sizeof h, sizeof d);
            char one[80];
            snprintf(one, sizeof one, " %s%llux%llu*%llux%llu", h.tag == RGFX_OP_COMPUTE_DISPATCH_THREADS ? "grid" : "groups",
                     (unsigned long long)d[0], (unsigned long long)d[1], (unsigned long long)d[3], (unsigned long long)d[4]);
            text += one;
            ++c.dispatches;
          } else if (trace && h.tag == 8) {
            end_pass(), text += " ask";
          } else if (h.tag >= 4102 && h.tag <= 4113) {
            ++c.draws, ++pass_draws;
          } else if (h.tag >= 8205 && h.tag <= 8208) {
            ++c.dispatches;
          }
          o += h.len;
        }
        if constexpr (trace) {
          end_pass();
          char tail[40];
          snprintf(tail, sizeof tail, " (%zu bytes)", record.size());
          std::lock_guard<std::mutex> tracing(trace_lock_);
          posted_text_[{q.create.obj_id, seqno}] = text + tail;
        }
      }
      at += words[1];
    }
    q.posted_seen = producer;
  }

  void note_delivery(Client& c, uint64_t start_ns, uint64_t end_ns,
                     std::vector<std::string>* deferred_logs) {
    if (!end_ns || end_ns < start_ns) return;
    const uint64_t now = record_now_ns();
    if (now < end_ns) return;
    const uint64_t gap_ms = (now - end_ns) / 1000000ull;
    ++c.lat_count;
    c.lat_sum_ms += gap_ms;
    if (gap_ms > c.lat_max_ms) c.lat_max_ms = gap_ms;
    ++c.lat_ms[gap_ms < 255 ? gap_ms : 255];
    c.lat_run_ns += end_ns - start_ns;
    if (!c.lat_first_ns) c.lat_first_ns = now;
    if (now - c.lat_first_ns < 1000000000ull) return;
    auto rank = [](uint64_t n, uint64_t p) { return (n * p + 99) / 100; };
    const uint64_t want50 = rank(c.lat_count, 50), want95 = rank(c.lat_count, 95), want99 = rank(c.lat_count, 99);
    uint64_t p50 = 0, p95 = 0, p99 = 0, seen = 0;
    bool got50 = false, got95 = false, got99 = false;
    for (int i = 0; i < 256; ++i) {
      seen += c.lat_ms[i];
      if (!got50 && seen >= want50) { p50 = static_cast<uint64_t>(i); got50 = true; }
      if (!got95 && seen >= want95) { p95 = static_cast<uint64_t>(i); got95 = true; }
      if (!got99 && seen >= want99) { p99 = static_cast<uint64_t>(i); got99 = true; }
    }
    deferred_logs->push_back(format_log(
        "delivery (an upper bound: a buffer split between encoders counts its later parts): %s: %llu "
        "completions over a %.1f s window, the GPU ran %.1f ms of them, each seen this long after the "
        "GPU ended it: p50 %llu ms, p95 %llu ms, p99 %llu ms, max %llu ms, mean %llu ms",
        c.name.c_str(), (unsigned long long)c.lat_count, (now - c.lat_first_ns) / 1e9,
        c.lat_run_ns / 1e6, (unsigned long long)p50, (unsigned long long)p95,
        (unsigned long long)p99, (unsigned long long)c.lat_max_ms,
        (unsigned long long)(c.lat_sum_ms / (c.lat_count ? c.lat_count : 1))));
    c.lat_first_ns = now;
    memset(c.lat_ms, 0, sizeof c.lat_ms);
    c.lat_count = c.lat_sum_ms = c.lat_max_ms = c.lat_run_ns = 0;
  }

  void note_gpu_time(Client& c, uint64_t start_ns, uint64_t end_ns,
                     std::vector<std::string>* deferred_logs) {
    if (!start_ns || end_ns < start_ns) return;
    const uint64_t now = record_now_ns();
    ++c.gpu_buffers;
    c.gpu_ns += end_ns - start_ns;
    if (end_ns - start_ns > c.gpu_longest_ns) c.gpu_longest_ns = end_ns - start_ns;
    if (!c.gpu_first_ns) c.gpu_first_ns = now;
    if (now - c.gpu_first_ns < 1000000000ull) return;
    deferred_logs->push_back(format_log(
        "the GPU: %s: %llu command buffers in %.2f s, %.1f ms of the GPU's time (longest %.1f); posted %llu "
        "(%llu KiB): %llu render passes, %llu draws, %llu blit and %llu compute encoders, %llu dispatches",
        c.name.c_str(), (unsigned long long)c.gpu_buffers, (now - c.gpu_first_ns) / 1e9, c.gpu_ns / 1e6,
        c.gpu_longest_ns / 1e6, (unsigned long long)c.posted_buffers, (unsigned long long)(c.posted_bytes >> 10),
        (unsigned long long)c.passes, (unsigned long long)c.draws, (unsigned long long)c.blits,
        (unsigned long long)c.computes, (unsigned long long)c.dispatches));
    c.gpu_buffers = c.gpu_ns = c.gpu_longest_ns = c.gpu_first_ns = 0;
    c.posted_buffers = c.posted_bytes = c.passes = c.computes = c.blits = c.draws = c.dispatches = 0;
  }

  bool still_runs(uint64_t queue, uint64_t seqno) {
    const uint64_t context = queue >> RGFX_CONTEXT_OBJ_ID_SHIFT;
    for (auto& [id, c] : clients_) {
      if (c->context != context) continue;
      for (const Queue& q : c->queues)
        if (q.create.obj_id == queue) return q.completed < seqno;
    }
    return false;
  }

  template <typename Gone>
  bool wait_for_surface_writers(const Client& c, uint32_t surface, Gone gone) {
    SurfaceWrites::Targets targets;
    {
      std::lock_guard<std::mutex> hold(surface_lock_);
      auto it = surfaces_.find(surface);
      if (it == surfaces_.end()) return true;
      for (const auto& w : it->second.writes)
        if ((w.first >> RGFX_CONTEXT_OBJ_ID_SHIFT) != c.context) targets.add(w);
    }
    if (targets.empty()) return true;
    std::unique_lock<std::mutex> queues(lock_);
    const auto start = std::chrono::steady_clock::now();
    const auto deadline = start + std::chrono::milliseconds(500);
    constexpr auto kPeerCheck = std::chrono::milliseconds(100);
    auto next_check = start + kPeerCheck;
    for (;;) {
      if (c.closed) return false;
      auto pending = targets.pending([&](uint64_t queue, uint64_t seq) { return still_runs(queue, seq); });
      if (!pending || std::chrono::steady_clock::now() >= deadline) {
        if (pending) VERBOSE("surface %u: a read view still has pending writes after 500 ms", surface);
        queues.unlock();
        return !gone();
      }
      queue_waiters_.wait_until(queues, pending->first, pending->second, std::min(deadline, next_check), c.id);
      if (std::chrono::steady_clock::now() >= next_check) {
        queues.unlock();
        if (gone()) return false;
        queues.lock();
        next_check = std::chrono::steady_clock::now() + kPeerCheck;
      }
    }
  }

  template <typename Gone>
  int32_t surface_block(Client& c, const uint64_t* in, const uint8_t* struct_in, uint32_t struct_in_size,
                        gpulink::Reply& rp, Gone gone) {
    const uint64_t size = in[2], ram_offset = in[6], length = in[7];
    const uint32_t surface = static_cast<uint32_t>(in[4]);
    if (!surfaces_in_place_ || in[3] != 1 || in[5] == 0 || !surface) return kIOReturnUnsupported;
    if (size == 0 || size > kSurfaceSpan || length == 0 || ram_offset % kPage || length % kPage ||
        ram_offset > ram_size_ || length > ram_size_ - ram_offset)
      return kIOReturnUnsupported;
    const bool with_layout = struct_in_size >= sizeof(RgfxSurfacePagesLayout);
    std::unique_lock<std::mutex> hold(surface_lock_);
    uint64_t offset = 0;
    BlockDeadline deadline{};
    for (;;) {
      auto it = surfaces_.find(surface);
      if (it == surfaces_.end()) {
        std::unique_lock<std::mutex> blocks(blocks_lock_, std::try_to_lock);
        if (!blocks) {
          hold.unlock();
          std::lock(hold, blocks);
          if (surfaces_.count(surface)) continue;
        }
        if (take_block(kSurfaceTaken, kPage, &offset, &c, deadline.through)) break;
        hold.unlock();
        if (!wait_for_blocks(blocks, deadline, &c, kSurfaceTaken, kPage)) return kIOReturnNoResources;
        blocks.unlock();
        if (gone()) return kIOReturnAborted;
        hold.lock();
        continue;
      }
      SurfaceBlock& b = it->second;
      if (b.making || b.releasing) {
        ++surface_retire_waiters_;
        surface_changed_.wait_for(hold, std::chrono::milliseconds(200));
        --surface_retire_waiters_;
        if (gone()) return kIOReturnAborted;
        continue;
      }
      if (b.ram_offset != ram_offset || b.length != length || b.size != size) return kIOReturnBadArgument;
      if (b.holds[c.id]++ == 0) {
        RgfxBlockGrant share = {};
        share.header.type = RGFX_CMD_BLOCK_SHARE;
        share.context = c.context;
        share.offset = b.offset;
        share.size = b.size;
        post(bytes_of(share));
        store32(region_ + b.offset + kSurfaceClientsAt, static_cast<uint32_t>(b.holds.size()));
      }
      rp.out[0] = b.offset, rp.out[1] = b.size, rp.out[2] = b.serial, rp.out[3] = 0, rp.out[4] = 1;
      rp.map_offset = b.offset;
      rp.map_size = kSurfaceSpan;
      return kIOReturnSuccess;
    }
    SurfaceBlock& b = surfaces_[surface];
    b.surface = surface;
    b.offset = offset;
    b.size = size;
    b.serial = ++surface_serials_;
    b.ram_offset = ram_offset;
    b.length = length;
    memset(const_cast<uint8_t*>(region_) + offset, 0, kSurfaceTaken);
    store32(region_ + offset + kSurfaceClientsAt, 1);
    RgfxPageRun run = {kSurfaceRamBase + ram_offset, length};
    memcpy(const_cast<uint8_t*>(region_) + offset + kSurfaceRunsFrom, &run, sizeof run);
    hold.unlock();
    struct {
      RgfxSurfacePages pages;
      RgfxSurfacePagesCache cache;
      RgfxSurfacePagesLayout layout;
    } message = {};
    static_assert(sizeof(RgfxSurfacePages) == RGFX_SURFACE_PAGES_CACHE_OFFSET, "the cache's part follows");
    static_assert(offsetof(decltype(message), layout) == RGFX_SURFACE_PAGES_LAYOUT_OFFSET, "then the layout");
    message.pages.header.type = RGFX_CMD_SURFACE_PAGES;
    message.pages.context = c.context;
    message.pages.run_count = 1;
    message.pages.block_offset = offset;
    message.pages.block_size = kSurfaceTotal;
    message.pages.runs_offset = offset + kSurfaceRunsFrom;
    message.pages.length = length;
    message.cache.flags = RGFX_SURFACE_PAGES_CACHED;
    if (with_layout) memcpy(&message.layout, struct_in, sizeof message.layout);
    auto bytes = bytes_of(message);
    if (!with_layout) bytes.size = RGFX_SURFACE_PAGES_LAYOUT_OFFSET;
    std::vector<uint8_t> reply;
    const int32_t r = post(bytes, RGFX_EVT_COMPLETE, &reply, nullptr, gone);
    const uint32_t status = r == kIOReturnSuccess ? status_of(reply) : RGFX_STATUS_REFUSED;
    if (r != kIOReturnSuccess || status != RGFX_STATUS_OK) {
      {
        hold.lock();
        if (r == kIOReturnSuccess && ++surfaces_refused_ <= 8)
          say("surface %u: the device refused its pages (status %u): it is copied", surface, status);
        surface_writes_.forget(surfaces_.at(surface).writes);
        surfaces_.erase(surface);
        surface_changed_.notify_all();
        hold.unlock();
      }
      if (r == kIOReturnSuccess) reclaim_block(offset, kSurfaceTaken);
      return r == kIOReturnSuccess ? kIOReturnUnsupported : r;
    }
    hold.lock();
    b.making = false;
    surfaces_by_offset_.emplace(offset, &b);
    b.holds[c.id] = 1;
    RgfxBlockGrant share = {};
    share.header.type = RGFX_CMD_BLOCK_SHARE;
    share.context = c.context;
    share.offset = offset;
    share.size = size;
    post(bytes_of(share));
    surface_changed_.notify_all();
    rp.out[0] = offset, rp.out[1] = size, rp.out[2] = b.serial, rp.out[3] = 1, rp.out[4] = 1;
    rp.map_offset = offset;
    rp.map_size = kSurfaceSpan;
    VERBOSE("surface %u: block %#llx in place, %llu KiB at %#llx%s", surface, (unsigned long long)offset,
            (unsigned long long)(length >> 10), (unsigned long long)ram_offset, with_layout ? "" : ", no layout");
    return kIOReturnSuccess;
  }

  int32_t surface_let_go(Client& c, uint64_t offset) {
    std::unique_lock<std::mutex> hold(surface_lock_);
    auto it = surfaces_by_offset_.find(offset);
    if (it == surfaces_by_offset_.end() || it->second->releasing) return kIOReturnBadArgument;
    SurfaceBlock& b = *it->second;
    auto mine = b.holds.find(c.id);
    if (mine == b.holds.end()) return kIOReturnBadArgument;
    if (--mine->second == 0) surface_drop(c, b, hold);
    return kIOReturnSuccess;
  }

  void surface_drop(Client& c, SurfaceBlock& b, std::unique_lock<std::mutex>& hold) {
    b.holds.erase(c.id);
    if (!b.holds.empty()) {
      RgfxBlockGrant unshare = {};
      unshare.header.type = RGFX_CMD_BLOCK_UNSHARE;
      unshare.context = c.context;
      unshare.offset = b.offset;
      unshare.size = b.size;
      post(bytes_of(unshare));
      store32(region_ + b.offset + kSurfaceClientsAt, static_cast<uint32_t>(b.holds.size()));
      hold.unlock();
      return;
    }
    b.releasing = true;
    const uint32_t surface = b.surface;
    const uint64_t offset = b.offset;
    while (b.syncing || b.warm_pins > 0) surface_changed_.wait(hold);
    hold.unlock();
    surface_release(c, surface, offset);
  }

  bool surface_release(Client& c, uint32_t surface, uint64_t offset) {
    RgfxBlockRelease release = {};
    release.header.type = RGFX_CMD_BLOCK_RELEASE;
    release.context = c.context;
    release.offset = offset;
    release.size = kSurfaceTotal;
    std::vector<uint8_t> reply;
    bool asked = false;
    post(bytes_of(release), RGFX_EVT_COMPLETE, &reply, nullptr, [&] {
      if (!asked) asked = present_none("a surface block's release waits", release.offset);
      return false;
    });
    const uint32_t status = status_of(reply);
    if (status == RGFX_STATUS_OK) {
      {
        std::lock_guard<std::mutex> hold(surface_lock_);
        surfaces_by_offset_.erase(offset);
        surface_writes_.forget(surfaces_.at(surface).writes);
        surfaces_.erase(surface);
      }
      surface_changed_.notify_all();
      reclaim_block(offset, kSurfaceTaken);
      return true;
    }
    {
      std::lock_guard<std::mutex> hold(surface_lock_);
      surfaces_[surface].releasing = false;
      VERBOSE("surface %u: the release of its block at %#llx was answered %u; asked again at a context's close",
              surface, (unsigned long long)offset, status);
    }
    surface_changed_.notify_all();
    return false;
  }

  void surfaces_release_unheld(Client& c) {
    size_t released = 0, kept = 0;
    std::unique_lock<std::mutex> hold(surface_lock_);
    for (auto it = surfaces_.begin(); it != surfaces_.end();) {
      SurfaceBlock& b = it->second;
      const uint32_t surface = it->first;
      if (b.making || b.releasing || !b.holds.empty()) {
        ++it;
        continue;
      }
      if (b.syncing || b.warm_pins > 0) {
        ++surface_retire_waiters_;
        surface_changed_.wait(hold);
        --surface_retire_waiters_;
        it = surfaces_.lower_bound(surface);
        continue;
      }
      b.releasing = true;
      const uint64_t offset = b.offset;
      hold.unlock();
      ++(surface_release(c, surface, offset) ? released : kept);
      hold.lock();
      it = surfaces_.upper_bound(surface);
    }
    if (released || kept)
      VERBOSE("context %u: after its close %zu surface blocks released, %zu refused again", c.context, released, kept);
  }

  void surface_let_go_all(Client& c) {
    std::unique_lock<std::mutex> hold(surface_lock_);
    for (auto it = surfaces_.begin(); it != surfaces_.end();) {
      SurfaceBlock& b = it->second;
      if (b.making || b.releasing || !b.holds.count(c.id)) {
        ++it;
        continue;
      }
      const uint32_t surface = it->first;
      surface_drop(c, b, hold);
      hold.lock();
      it = surfaces_.upper_bound(surface);
    }
  }

  int32_t surface_lock(int fd, uint32_t surface, bool read_only) {
    std::unique_lock<std::mutex> hold(surface_lock_);
    constexpr auto kSurfacePeerCheck = std::chrono::milliseconds(200);
    auto next_check = std::chrono::steady_clock::now() + kSurfacePeerCheck;
    for (;;) {
      auto it = surfaces_.find(surface);
      if (it == surfaces_.end()) return kIOReturnSuccess;
      SurfaceBlock& b = it->second;
      if (!b.making && !b.releasing && !b.syncing) break;
      surface_changed_.wait_until(hold, next_check);
      if (std::chrono::steady_clock::now() >= next_check) {
        hold.unlock();
        const bool is_gone = peer_gone(fd);
        hold.lock();
        next_check = std::chrono::steady_clock::now() + kSurfacePeerCheck;
        if (is_gone) return kIOReturnAborted;
      }
    }
    SurfaceBlock& b = surfaces_[surface];
    ++surface_locks_;
    const bool written = b.written;
    if (!written && b.writes.empty()) {
      if (!read_only) store64(region_ + b.offset + kSurfaceGenAt, ++b.cpu_gen);
      return kIOReturnSuccess;
    }
    b.syncing = true;
    const std::vector<std::pair<uint64_t, uint64_t>> writes = b.writes;
    const uint64_t serial = b.serial, offset = b.offset;
    b.written = false;
    hold.unlock();
    int32_t result = kIOReturnSuccess;
    if (!writes.empty()) {
      SurfaceWrites::Targets targets;
      for (const auto& w : writes) targets.add(w);
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
      constexpr auto kQueuePeerCheck = std::chrono::milliseconds(100);
      auto next_qcheck = std::chrono::steady_clock::now() + kQueuePeerCheck;
      std::unique_lock<std::mutex> queues(lock_);
      while (result == kIOReturnSuccess) {
        auto pending = targets.pending([&](uint64_t queue, uint64_t seq) { return still_runs(queue, seq); });
        if (!pending) break;
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
          if (++surface_waits_out_ <= 8)
            say("surface %u: a CPU lock goes on with a command buffer that writes it not complete after 5 s",
                surface);
          break;
        }
        queue_waiters_.wait_until(queues, pending->first, pending->second, std::min(deadline, next_qcheck));
        if (std::chrono::steady_clock::now() >= next_qcheck) {
          queues.unlock();
          const bool is_gone = peer_gone(fd);
          queues.lock();
          next_qcheck = std::chrono::steady_clock::now() + kQueuePeerCheck;
          if (is_gone) result = kIOReturnAborted;
        }
      }
    }
    if (written && result == kIOReturnSuccess) {
      RgfxSurfaceDownload download = {};
      download.header.type = RGFX_CMD_SURFACE_DOWNLOAD;
      download.block_offset = offset;
      std::vector<uint8_t> reply;
      result = post(bytes_of(download), RGFX_EVT_COMPLETE, &reply, nullptr, [&] { return peer_gone(fd); });
      if (result == kIOReturnSuccess && status_of(reply) != RGFX_STATUS_OK && ++surface_downloads_refused_ <= 8)
        say("surface %u: the device's copy was not written to its pages (status %u)", surface, status_of(reply));
    }
    hold.lock();
    auto it = surfaces_.find(surface);
    if (it != surfaces_.end() && it->second.serial == serial) {
      SurfaceBlock& now = it->second;
      now.syncing = false;
      if (result == kIOReturnSuccess) {
        if (written) ++surface_downloads_;
        surface_writes_.downloaded(now.writes, writes);
        if (!read_only) store64(region_ + now.offset + kSurfaceGenAt, ++now.cpu_gen);
      } else if (written) {
        now.written = true;
      }
    }
    surface_changed_.notify_all();
    return result;
  }

  int32_t surface_gone(int fd, uint32_t surface) {
    std::unique_lock<std::mutex> hold(surface_lock_);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    constexpr auto kGonePeerCheck = std::chrono::milliseconds(100);
    auto next_check = std::chrono::steady_clock::now() + kGonePeerCheck;
    while (surfaces_.count(surface)) {
      if (std::chrono::steady_clock::now() >= deadline) return kIOReturnTimeout;
      surface_changed_.wait_until(hold, std::min(deadline, next_check));
      if (!surfaces_.count(surface)) break;
      if (std::chrono::steady_clock::now() >= next_check) {
        hold.unlock();
        const bool is_gone = peer_gone(fd);
        hold.lock();
        next_check = std::chrono::steady_clock::now() + kGonePeerCheck;
        if (is_gone) return kIOReturnAborted;
      }
    }
    return kIOReturnSuccess;
  }

  bool display_start() {
    if (display_queue_) return true;
    if (display_failed_) return false;
    display_failed_ = true;
    uint64_t offset = 0;
    uint32_t context;
    BlockDeadline deadline{};
    {
      std::unique_lock<std::mutex> blocks(blocks_lock_);
      while (!take_block(kDisplayBlock, kPage, &offset)) {
        if (!wait_for_blocks(blocks, deadline)) {
          say("the display: no room for its queue's rings");
          return false;
        }
      }
    }
    {
      std::lock_guard<std::mutex> hold(lock_);
      context = next_context_;
      next_context_ = next_context_ + 1 < kContextNumberLimit ? next_context_ + 1 : 1;
    }
    RgfxBlockGrant grant = {};
    grant.header.type = RGFX_CMD_BLOCK_GRANT;
    grant.context = context;
    grant.offset = offset;
    grant.size = kDisplayBlock;
    post(bytes_of(grant));
    RgfxQueueCreate open = {};
    open.header.type = RGFX_CMD_QUEUE_CREATE;
    open.obj_id = (static_cast<uint64_t>(context) << RGFX_CONTEXT_OBJ_ID_SHIFT) | 1;
    open.submit_offset = offset;
    open.complete_offset = offset + kDisplayBlock / 2;
    open.submit_data_size = kDisplayRing;
    open.complete_data_size = kDisplayRing;
    open.vector = RGFX_CONTROL_VECTOR;
    display_consumed_ = load64(region_ + open.complete_offset + kConsumer);
    store32(region_ + open.complete_offset + kArmed, 1);
    display_complete_.store(open.complete_offset);
    std::vector<uint8_t> reply;
    post(bytes_of(open), RGFX_EVT_COMPLETE, &reply);
    if (status_of(reply) != RGFX_STATUS_OK) {
      say("the display: its queue's create was answered %u", status_of(reply));
      display_complete_.store(0);
      return false;
    }
    std::lock_guard<std::mutex> hold(lock_);
    display_context_ = context;
    display_queue_ = open.obj_id;
    display_failed_ = false;
    say("the display holds context %u", context);
    return true;
  }

  uint64_t display_event(uint64_t name) {
    {
      std::lock_guard<std::mutex> hold(lock_);
      auto it = events_.find(name);
      if (it == events_.end() || !it->second.exported) return 0;
    }
    std::lock_guard<std::mutex> display(display_lock_);
    {
      std::lock_guard<std::mutex> hold(lock_);
      auto it = events_.find(name);
      if (it == events_.end() || !it->second.exported) return 0;
      if (it->second.display_obj) return it->second.display_obj;
    }
    if (!display_start()) return 0;
    const uint64_t obj = (static_cast<uint64_t>(display_context_) << RGFX_CONTEXT_OBJ_ID_SHIFT) | ++display_ids_;
    {
      std::lock_guard<std::mutex> hold(lock_);
      auto it = events_.find(name);
      if (it == events_.end() || !it->second.exported) return 0;
      display_events_.link(it->second, obj);
    }
    std::vector<uint8_t> reply;
    post(bytes_of(rgfxSharedEventImportMessage(obj, name, display_queue_)), RGFX_EVT_SHARED_EVENT_VALUE,
         &reply);
    RgfxSharedEventValue answer = {};
    if (reply.size() >= sizeof answer) memcpy(&answer, reply.data(), sizeof answer);
    std::lock_guard<std::mutex> hold(lock_);
    auto it = events_.find(name);
    if (it == events_.end() || it->second.display_obj != obj) return 0;
    EventPort& e = it->second;
    if (reply.size() < sizeof answer || answer.status != RGFX_STATUS_OK) {
      say("the display: no event of port %llu (status %u)", (unsigned long long)name, answer.status);
      display_events_.unlink(e);
      return 0;
    }
    e.imported(answer.value);
    VERBOSE("the display: event %#llx of port %llu, at %llu", (unsigned long long)obj,
            (unsigned long long)name, (unsigned long long)answer.value);
    return obj;
  }

  int32_t display_wait(int fd, const PeerWatcher::Watch* peer, uint64_t name, uint64_t value,
                       uint64_t timeout_ms, uint64_t* now) {
    std::unique_lock<std::mutex> hold(lock_);
    if (auto it = events_.find(name); it == events_.end() || !it->second.display_ready) {
      hold.unlock();
      if (!display_event(name)) return kIOReturnNotReady;
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    constexpr auto kEventPeerCheck = std::chrono::milliseconds(200);
    auto next_check = std::chrono::steady_clock::now() + kEventPeerCheck;
    if (!hold.owns_lock()) hold.lock();
    for (;;) {
      auto it = events_.find(name);
      if (it == events_.end()) return kIOReturnAborted;
      const bool use_watch = peer && !peer->fallback.load(std::memory_order_acquire);
      if (use_watch && peer->gone.load(std::memory_order_acquire)) return kIOReturnAborted;
      *now = it->second.value;
      if (*now >= value) return kIOReturnSuccess;
      if (std::chrono::steady_clock::now() >= deadline) return kIOReturnTimeout;
      if (use_watch) {
        events_changed_.wait_until(hold, deadline);
      } else {
        events_changed_.wait_until(hold, std::min(deadline, next_check));
        if (std::chrono::steady_clock::now() >= next_check) {
          hold.unlock();
          const bool is_gone = peer_gone(fd);
          hold.lock();
          next_check = std::chrono::steady_clock::now() + kEventPeerCheck;
          if (is_gone) return kIOReturnAborted;
        }
      }
    }
  }

  bool display_event_admit(uint64_t name) {
    std::lock_guard<std::mutex> hold(lock_);
    auto it = events_.find(name);
    return it != events_.end() && it->second.exported && it->second.display_ready;
  }

  bool display_event_ready(uint64_t name) {
    if (display_event_admit(name)) return true;
    return display_event(name) != 0;
  }

  int32_t display_signal(uint64_t name, uint64_t value) {
    uint64_t obj = 0;
    {
      std::lock_guard<std::mutex> hold(lock_);
      auto it = events_.find(name);
      if (it == events_.end() || !it->second.exported) return kIOReturnNotReady;
      if (it->second.display_ready) obj = it->second.display_obj;
    }
    if (!obj) obj = display_event(name);
    if (!obj) return kIOReturnNotReady;
    std::lock_guard<std::mutex> display(display_lock_);
    {
      std::lock_guard<std::mutex> hold(lock_);
      auto it = events_.find(name);
      if (it == events_.end() || !it->second.display_ready || it->second.display_obj != obj)
        return kIOReturnNotReady;
    }
    RgfxSharedEventSetValue set = {};
    set.header.type = RGFX_CMD_SHARED_EVENT_SET_VALUE;
    set.obj_id = obj;
    set.value = value;
    post(bytes_of(set));
    std::lock_guard<std::mutex> hold(lock_);
    auto it = events_.find(name);
    if (it != events_.end() && it->second.value < value) it->second.value = value;
    events_changed_.notify_all();
    return kIOReturnSuccess;
  }

  int32_t present(uint32_t surface, uint64_t* copied, uint64_t since_ns, uint64_t period_ns,
                  uint64_t epoch, uint32_t swap, uint64_t not_before_ns, FrameTrace* frame = nullptr,
                  int render_ms = 0, const RgfxPresentSurfaceWait* signal = nullptr) {
    *copied = 0;
    if (!display_out_) return kIOReturnUnsupported;
    if (surface == 0) {
      std::lock_guard<std::mutex> hold(present_lock_);
      PresentStage stage(frame);
      stage.locked();
      hide_epoch_.fetch_add(1, std::memory_order_relaxed);
      display_out_->hide();
      if (shown_surface_) stage.posted(post_present(0));
      return kIOReturnSuccess;
    }
    if (!display_out_->showing()) {
      present_none("the app shows nothing", 0, frame);
      if (!display_out_->wait_until_showing(std::chrono::milliseconds(kHiddenPresentWaitMs)))
        return kIOReturnUnsupported;
      since_ns = 0;
    }
    if (period_ns) {
      const int64_t clamped = display_clamp_period_ns(static_cast<int64_t>(period_ns),
                                                      display_out_->display_period_ns());
      if (clamped > 0) period_ns = static_cast<uint64_t>(clamped);
    }
    std::unique_lock<std::mutex> hold(present_lock_);
    PresentStage stage(frame);
    stage.locked();
    if (epoch != hide_epoch_.load(std::memory_order_relaxed) || surface == refused_surface_)
      return kIOReturnUnsupported;
    display_out_->note_presented(swap, not_before_ns);
    const uint64_t seqno = stage.posted(post_present(surface, signal));
    auto pending = copies_.emplace(seqno, CopyState::kPending).first;
    const int drawn_ms = present_drawn_ms_ + render_ms;
    copy_changed_.wait_for(hold, std::chrono::milliseconds(drawn_ms),
                           [&] { return pending->second != CopyState::kPending; });
    const CopyState state = pending->second;
    if (frame) {
      frame->mark(FrameTrace::Notified);
      frame->state = state == CopyState::kDrawn ? "drawn" : state == CopyState::kRefused ? "refused" : "pending";
    }
    copies_.erase(pending);
    if (state == CopyState::kRefused) {
      display_out_->forget_presented(swap);
      return kIOReturnUnsupported;
    }
    const bool drawn = state == CopyState::kDrawn;
    if (drawn) {
      display_out_->note_drawn(swap);
      *copied = 1;
    } else {
      if (++presents_not_drawn_ <= 10 || presents_not_drawn_ % 256 == 0)
        say("the display: no copy of surface %u's present after %d ms (%llu so far)", surface, drawn_ms,
            (unsigned long long)presents_not_drawn_.load());
    }
    hold.unlock();
    const uint64_t now = since_ns ? record_now_ns() : 0;
    const int64_t actual_ns = now > since_ns ? static_cast<int64_t>(now - since_ns) : 0;
    if (perf_.refresh_due(actual_ns)) {
      if (placement_fd_ < 0) {
        apply_placement();
      } else {
        const uint64_t request = 1;
        (void)write(placement_fd_, &request, sizeof request);
      }
    }
    if (actual_ns && period_ns && g_frame_hint)
      frame_hint_.report(actual_ns, static_cast<int64_t>(period_ns), drawn, placement_fd_ >= 0);
    return kIOReturnSuccess;
  }

  bool present_none(const char* why, uint64_t releasing = 0, FrameTrace* frame = nullptr) {
    std::lock_guard<std::mutex> hold(present_lock_);
    PresentStage stage(frame);
    stage.locked();
    if (!shown_surface_) return false;
    if (releasing && shown_block_ && releasing != shown_block_) return false;
    if (why) VERBOSE("the display lets go of surface %u: %s", shown_surface_, why);
    stage.posted(post_present(0));
    return true;
  }

  uint64_t post_present(uint32_t surface, const RgfxPresentSurfaceWait* signal = nullptr) {
    struct {
      RgfxPresentSurface show;
      RgfxPresentSurfaceGen gen;
      RgfxPresentSurfaceWait signal;
    } message = {};
    static_assert(offsetof(decltype(message), gen) == RGFX_PRESENT_SURFACE_GEN_OFFSET, "the generation follows");
    static_assert(offsetof(decltype(message), signal) == RGFX_PRESENT_SURFACE_WAIT_OFFSET, "the signal follows");
    message.show.header.type = RGFX_CMD_PRESENT_SURFACE;
    message.show.iosurface_id = surface;
    message.show.transaction_id = ++present_ids_;
    bool cached = false;
    shown_block_ = 0;
    if (surface) {
      std::lock_guard<std::mutex> hold(surface_lock_);
      auto it = surfaces_.find(surface);
      if (it != surfaces_.end() && !it->second.making && !it->second.releasing) {
        cached = true;
        shown_block_ = it->second.offset;
        message.gen.cpu_gen = it->second.cpu_gen;
      }
    }
    uint64_t seqno = 0;
    if (signal) {
      message.signal = *signal;
      if (!cached) message.signal.flags |= RGFX_PRESENT_WAIT_NO_GEN;
    }
    const size_t size = signal ? sizeof message : cached ? RGFX_PRESENT_SURFACE_WAIT_OFFSET : sizeof message.show;
    post(ControlMessage{reinterpret_cast<const uint8_t*>(&message), size},
         0, nullptr, &seqno, [] { return false; });
    presents_[seqno] = surface;
    shown_surface_ = surface;
    shown_surface_hint_.store(surface, std::memory_order_relaxed);
    shown_seqno_ = seqno;
    return seqno;
  }

  bool present_answered(uint64_t seqno, uint32_t status) {
    std::lock_guard<std::mutex> hold(present_lock_);
    auto it = presents_.find(seqno);
    if (it == presents_.end()) return false;
    if (status == RGFX_STATUS_OK) {
      refused_surface_ = 0;
    } else {
      if (seqno == shown_seqno_) shown_block_ = 0;
      refused_surface_ = it->second;
      if (auto pending = copies_.find(seqno); pending != copies_.end()) {
        pending->second = CopyState::kRefused;
        copy_changed_.notify_all();
      }
      if (++presents_refused_ <= 10 || presents_refused_ % 256 == 0)
        say("the display: the present of surface %u was answered %u (%u so far)", it->second, status,
            presents_refused_);
    }
    presents_.erase(it);
    return true;
  }

  static bool last_library_chunk(const uint8_t* message, uint64_t size) {
    RgfxLibraryFromRegion chunk;
    if (size < sizeof chunk) return false;
    memcpy(&chunk, message, sizeof chunk);
    const uint64_t end = chunk.chunk_offset + chunk.byte_length;
    return end < chunk.chunk_offset || end >= chunk.total_length;
  }

  static bool send_packet(int fd, const gpulink::Reply& rp, const std::vector<uint8_t>& struct_out, int pass_fd) {
    iovec iov[2] = {{const_cast<gpulink::Reply*>(&rp), sizeof rp},
                    {const_cast<uint8_t*>(struct_out.data()), struct_out.size()}};
    msghdr msg = {};
    msg.msg_iov = iov;
    msg.msg_iovlen = struct_out.empty() ? 1 : 2;
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))] = {};
    if (pass_fd >= 0) {
      msg.msg_control = control;
      msg.msg_controllen = sizeof control;
      cmsghdr* cm = CMSG_FIRSTHDR(&msg);
      cm->cmsg_level = SOL_SOCKET;
      cm->cmsg_type = SCM_RIGHTS;
      cm->cmsg_len = CMSG_LEN(sizeof(int));
      memcpy(CMSG_DATA(cm), &pass_fd, sizeof(int));
    }
    ssize_t n;
    do n = sendmsg(fd, &msg, MSG_NOSIGNAL);
    while (n < 0 && errno == EINTR);
    return n == static_cast<ssize_t>(sizeof rp + struct_out.size());
  }

  RvgGraphicsDevice* device_ = nullptr;
  volatile uint8_t* region_ = nullptr;
  uint64_t size_ = 0;
  int region_fd_ = -1;
  uint64_t features_ = 0, taken_ = 0;
  uint32_t features_ext_ = 0;

  std::mutex irq_lock_;
  std::condition_variable irq_changed_;
  uint64_t raised_ = 0;
  std::vector<uint8_t> posted_scratch_;
  std::thread service_;
  uint64_t consumed_ = 0;

  std::mutex post_lock_;
  std::mutex trace_lock_;
  std::map<uint64_t, std::pair<uint32_t, uint32_t>> sizes_;
  std::unordered_map<uint64_t, std::string> names_;
  std::unordered_map<uint64_t, uint32_t> formats_;
  std::unordered_map<uint64_t, char> kinds_;
  std::unordered_map<uint64_t, uint64_t> where_;
  std::unordered_map<std::string, int> shown_;
  std::map<std::pair<uint64_t, uint64_t>, std::string> posted_text_;
  uint64_t trace_base_ns_ = 0;
  const uint64_t batch_features_ = g_batch ? kRgfxKextFeatureSubmitBatch | kRgfxKextFeatureQueuePublish : 0;
  uint64_t produced_ = 0;
  uint64_t seqno_ = 0;

  std::mutex blocks_lock_;
  std::condition_variable blocks_changed_;
  uint32_t reclaiming_ = 0;
  std::map<uint64_t, uint64_t> free_;

  void on_peer_gone(uint64_t watch_id) {
    std::lock_guard<std::mutex> hold(lock_);
    auto it = conn_clients_.find(watch_id);
    if (it != conn_clients_.end()) it->second->wakes_changed.notify_all();
    deferred_changed_.notify_all();
    events_changed_.notify_all();
  }

  std::mutex lock_;
  std::unordered_map<uint64_t, Client*> conn_clients_;
  QueueWaiters queue_waiters_;
  std::condition_variable events_changed_;
  std::condition_variable deferred_changed_;
  std::map<uint64_t, Waiter> waiters_;
  std::thread block_worker_;
  std::condition_variable returns_changed_;
  std::array<BlockReturn, kReturnSlots> returns_{};
  size_t returns_count_ = 0;
  DeferredAnswers deferred_answers_;
  std::unique_ptr<SharedPipelines> shared_pipelines_;
  struct RefusedPipeline {
    std::vector<uint8_t> reply;
    std::chrono::steady_clock::time_point at;
  };
  static constexpr auto kRefusalCacheTtl = std::chrono::seconds(30);
  std::unordered_map<uint64_t, RefusedPipeline> refused_pipelines_;
  std::map<uint64_t, std::unique_ptr<Client>> clients_;
  uint64_t client_ids_ = 0;
  RgfxContextSlots slots_ = kRgfxContextSlotsEmpty;
  uint32_t context_units_ = kRgfxContextOldSpanUnits;
  uint32_t next_context_ = 1;
  const void* id_owners_[RGFX_RESOURCE_ID_SMALL_CHUNKS] = {};
  DisplayEvents display_events_;
  std::map<uint64_t, EventPort> events_;
  uint64_t event_names_ = 0;
  uint32_t display_context_ = 0;
  uint64_t display_queue_ = 0;

  std::mutex display_lock_;
  bool display_failed_ = false;
  uint64_t display_ids_ = 1;
  std::atomic<uint64_t> display_complete_{0};
  uint64_t display_consumed_ = 0;

  bool snapshot_live_surfaces(int* fd, uint64_t* base, uint64_t* size,
                              std::vector<idroid::swap_warm::MemfdRange>* out) {
    if (!surfaces_in_place_ || ram_fd_ < 0 || !ram_base_ || !ram_size_ || !out) return false;
    *fd = ram_fd_;
    *base = reinterpret_cast<uint64_t>(ram_base_);
    *size = ram_size_;
    const uint32_t shown = shown_surface_hint_.load(std::memory_order_relaxed);
    struct Entry {
      uint32_t id;
      uint64_t serial;
      uint64_t off;
      uint64_t len;
    };
    std::vector<Entry> live;
    {
      std::lock_guard<std::mutex> hold(surface_lock_);
      live.reserve(surfaces_.size());
      for (const auto& [id, b] : surfaces_) {
        if (b.making || b.releasing || b.holds.empty() || !b.length) continue;
        if (b.ram_offset >= ram_size_ || b.length > ram_size_ - b.ram_offset) continue;
        live.push_back({id, b.serial, b.ram_offset, b.length});
      }
    }
    if (live.empty()) return false;
    std::sort(live.begin(), live.end(), [shown](const Entry& a, const Entry& b) {
      const bool a_shown = (a.id == shown);
      const bool b_shown = (b.id == shown);
      if (a_shown != b_shown) return a_shown;
      return a.serial > b.serial;
    });
    out->clear();
    out->reserve(live.size());
    for (const auto& e : live) out->push_back({e.off, e.len, e.id, e.serial});
    return true;
  }

  bool pin_surface_for_warm(uint32_t id, uint64_t serial) {
    std::lock_guard<std::mutex> hold(surface_lock_);
    auto it = surfaces_.find(id);
    if (it == surfaces_.end()) return false;
    SurfaceBlock& b = it->second;
    if (b.making || b.releasing || b.holds.empty() || b.serial != serial) return false;
    ++b.warm_pins;
    return true;
  }

  void unpin_surface_for_warm(uint32_t id, uint64_t serial) {
    bool notify = false;
    {
      std::lock_guard<std::mutex> hold(surface_lock_);
      auto it = surfaces_.find(id);
      if (it != surfaces_.end() && it->second.serial == serial && it->second.warm_pins > 0) {
        if (--it->second.warm_pins == 0) notify = true;
      }
    }
    if (notify) surface_changed_.notify_all();
  }

  int ram_fd_ = -1;
  void* ram_base_ = nullptr;
  uint64_t ram_size_ = 0;
  bool surfaces_in_place_ = false;
  std::mutex surface_lock_;
  std::condition_variable surface_changed_;
  size_t surface_retire_waiters_ = 0;
  std::map<uint32_t, SurfaceBlock> surfaces_;
  std::unordered_map<uint64_t, SurfaceBlock*> surfaces_by_offset_;
  SurfaceWrites surface_writes_;
  uint64_t surface_serials_ = 0;
  uint64_t surface_polls_ = 0, surface_checks_ = 0, surface_deferred_ = 0;
  uint64_t surface_locks_ = 0, surface_downloads_ = 0;
  uint32_t surfaces_refused_ = 0, surface_downloads_refused_ = 0, surface_waits_out_ = 0;

  DisplayOut* display_out_ = nullptr;
  static constexpr uint32_t kPresentCopied = 0x49444350;
  static constexpr uint64_t kSwapWaitMaxMs = 60000;
  static constexpr int kHiddenPresentWaitMs = 100;
  int present_drawn_ms_ = kPresentDrawnMs;
  std::atomic<uint64_t> presents_not_drawn_{0};
  FrameHint frame_hint_{say, g_guest_work_hint};
  enum class CopyState : uint8_t { kPending, kDrawn, kRefused };
  std::atomic<uint64_t> hide_epoch_{0};
  std::mutex present_lock_;
  std::condition_variable copy_changed_;
  std::map<uint64_t, CopyState> copies_;
  uint32_t present_ids_ = 0;
  std::map<uint64_t, uint32_t> presents_;
  uint32_t refused_surface_ = 0;
  uint32_t shown_surface_ = 0;
  std::atomic<uint32_t> shown_surface_hint_{0};
  uint64_t shown_seqno_ = 0;
  uint64_t shown_block_ = 0;
  uint32_t presents_refused_ = 0;

  std::mutex size_cache_lock_;
  std::unordered_map<SizeDescKey, RgfxSizeAndAlign, SizeDescHash> size_cache_cur_, size_cache_prev_;
  GpuPerf perf_{say};
  MemWarm warm_{say};
  const int placement_fd_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  PeerWatcher peers_;
};

}

static std::atomic<bool> started{false};

static void exit_on_sigterm() {
  sigset_t blocked;
  sigemptyset(&blocked);
  sigaddset(&blocked, SIGTERM);
  sigaddset(&blocked, SIGUSR1);
  sigaddset(&blocked, SIGUSR2);
  pthread_sigmask(SIG_BLOCK, &blocked, nullptr);
  sigset_t set;
  sigemptyset(&set);
  sigaddset(&set, SIGTERM);
  std::thread([set] {
    int sig = 0;
    while (sigwait(&set, &sig) != 0 || sig != SIGTERM) {
    }
    if (!started.load()) {
      fprintf(stderr, "gpu-host: SIGTERM before the host started: exiting\n");
      _exit(0);
    }
    fprintf(stderr, "gpu-host: SIGTERM: quiescing, then exiting\n");
    bool clean = rvg_quiesce_for_exit(2500);
    fprintf(stderr, "gpu-host: quiesced (%s)\n", clean ? "clean" : "not clean");
    _exit(0);
  }).detach();
}

static bool use_driver(const char* dir, bool adapt) {
  char exe[4096];
  ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
  if (n <= 0) return false;
  exe[n] = 0;
  const char* slash = strrchr(exe, '/');
  if (!slash) return false;
  std::string here(exe, slash - exe + 1);
  std::string shim = here + "libidroid_vulkan.so";
  std::string driver(dir ? dir : "");
  if (dir) {
    if (driver.empty() || driver.back() != '/') driver += '/';
    setenv("IDROID_VULKAN_DRIVER_DIR", driver.c_str(), 1);
    setenv("IDROID_VULKAN_HOOK_DIR", here.c_str(), 1);
  }
  if (adapt) setenv("IDROID_VULKAN_ADAPT", "1", 1);
  setenv("LD_PRELOAD", shim.c_str(), 1);
  if (!dlopen(shim.c_str(), RTLD_NOW | RTLD_GLOBAL)) {
    fprintf(stderr, "gpu-host: %s: %s\n",
            dir ? "--driver" : adapt ? "--adapt" : "extension filter", dlerror());
    return false;
  }
  if (dir) fprintf(stderr, "gpu-host: Vulkan through the driver in %s\n", driver.c_str());
  if (adapt) fprintf(stderr, "gpu-host: Vulkan through the 1.3 adapter\n");
  return true;
}

static void start_binder_pool() {
  void* lib = dlopen("libbinder_ndk.so", RTLD_LAZY);
  if (!lib) return;
  auto set_max = reinterpret_cast<bool (*)(uint32_t)>(
      dlsym(lib, "ABinderProcess_setThreadPoolMaxThreadCount"));
  auto start = reinterpret_cast<void (*)()>(dlsym(lib, "ABinderProcess_startThreadPool"));
  if (set_max) set_max(2);
  if (start) start();
}

static bool extension_filter_requested() {
  const char* list = getenv("IDROID_VULKAN_HIDE_EXTENSIONS");
  for (const char* p = list; p && *p; p++) {
    if (*p != ',' && *p != ' ' && *p != '\t') return true;
  }
  const char* feedback = getenv("IDROID_VULKAN_HIDE_FEEDBACK_LOOP");
  return feedback && *feedback && strcmp(feedback, "0") != 0;
}

static bool parse_wait_ms(const char* text, int* out) {
  if (!text || !*text) return false;
  char* end = nullptr;
  long value = strtol(text, &end, 10);
  if (!end || *end || value <= 0 || value > 60000) return false;
  *out = static_cast<int>(value);
  return true;
}

int main(int argc, char** argv) {
  exit_on_sigterm();
  int arg = 1;
  const char* relay = nullptr;
  const char* driver = nullptr;
  bool adapt = false;
  uint32_t mode_width = 1170, mode_height = 2532;
  uint64_t surface_ram_mib = 1024;
  int present_wait_ms = 0;
  for (; arg < argc && argv[arg][0] == '-'; arg++) {
    if (!strcmp(argv[arg], "-v")) {
      g_verbose = true;
    } else if (!strcmp(argv[arg], "--display") && arg + 1 < argc) {
      relay = argv[++arg];
    } else if (!strcmp(argv[arg], "--mode") && arg + 1 < argc &&
               sscanf(argv[arg + 1], "%ux%u", &mode_width, &mode_height) == 2) {
      arg++;
    } else if (!strcmp(argv[arg], "--surface-ram") && arg + 1 < argc) {
      surface_ram_mib = strtoull(argv[++arg], nullptr, 0);
    } else if (!strcmp(argv[arg], "--trace")) {
      g_trace = g_verbose = true;
    } else if (!strcmp(argv[arg], "--trace-draws")) {
      g_trace_draws = g_trace = g_verbose = true;
    } else if (!strcmp(argv[arg], "--trace-frames")) {
      g_trace_frames = true;
    } else if (!strcmp(argv[arg], "--trace-pipelines")) {
      g_trace_pipelines = true;
    } else if (!strcmp(argv[arg], "--env") && arg + 1 < argc) {
      char* pair = strdup(argv[++arg]);
      char* value = strchr(pair, '=');
      if (!value) {
        fprintf(stderr, "gpu-host: --env takes NAME=VALUE\n");
        return 2;
      }
      *value = 0;
      setenv(pair, value + 1, 1);
      free(pair);
    } else if (!strcmp(argv[arg], "--driver") && arg + 1 < argc) {
      driver = argv[++arg];
    } else if (!strcmp(argv[arg], "--adapt")) {
      adapt = true;
    } else if (!strcmp(argv[arg], "--present-wait-ms")) {
      if (arg + 1 >= argc || !parse_wait_ms(argv[++arg], &present_wait_ms)) {
        fprintf(stderr, "gpu-host: --present-wait-ms takes a positive number of milliseconds\n");
        return 2;
      }
    } else if (!strcmp(argv[arg], "--no-batch")) {
      g_batch = false;
    } else if (!strcmp(argv[arg], "--no-frame-hint")) {
      g_frame_hint = false;
    } else if (!strcmp(argv[arg], "--no-guest-work-hint")) {
      g_guest_work_hint = false;
    } else {
      break;
    }
  }
  if (argc - arg != 1) {
    fprintf(stderr,
            "usage: gpu-host [-v] [--trace|--trace-draws] [--display RELAY [--mode WxH]] [--surface-ram MiB] [--no-batch]\n"
            "                [--trace-frames] [--trace-pipelines] [--no-frame-hint] [--no-guest-work-hint]\n"
            "                [--driver DIR] [--adapt] [--present-wait-ms MS] SOCKET\n"
            "  SOCKET           \"@name\" is a socket in the abstract namespace\n"
            "  --surface-ram N  the IOSurfaces' memory, which the GPU uses in place: N MiB (1024; 0: none,\n"
            "                   every surface is copied)\n"
            "  --trace          -v, and a line for each command buffer the GPU completed: when it ran, how\n"
            "                   long, its encoders, each render pass's first colour, load, store and draws\n"
            "  --trace-pipelines  log pipeline object IDs and shader names at creation for device-loss reports\n"
            "  --trace-draws    --trace, and in each render pass the fragment function of every pipeline\n"
            "                   it sets, with the draws made with it, its scissors and its fragment\n"
            "                   textures; every texture with the low bits of its object\n"
            "  --trace-frames   display request stages in monotonic ns, including failed copies\n"
            "  --env NAME=VALUE the environment variable, set before the library is loaded\n"
            "  --no-batch       the bundle's creates and destroys one a call, not held and sent together\n"
            "  --no-frame-hint  no performance hint session of this process's threads, which each frame's\n"
            "                   time from its swap to the window's picture is reported to (frame_hint.hpp)\n"
            "  --no-guest-work-hint  use the host's work duration for both frame hint sessions\n"
            "  --driver DIR     Vulkan through the driver in DIR (libvulkan_freedreno.so) in place of the\n"
            "                   device's own, by libidroid_vulkan.so beside this program\n"
            "  --adapt          show Vulkan 1.1 and 1.2 drivers to the runtime as 1.3\n"
            "  --present-wait-ms MS  how long a present waits for its picture before it goes on without it:\n"
            "                   default 50 (250 for PanVK); IDROID_PRESENT_WAIT_MS overrides the default\n"
            "  --display RELAY  the panel's pictures go to the app as the GPU's buffers; RELAY is the\n"
            "                   command that runs the display link's relay as the app's user\n");
    return 2;
  }
  if (present_wait_ms <= 0) {
    const char* env = getenv("IDROID_PRESENT_WAIT_MS");
    if (env && *env && !parse_wait_ms(env, &present_wait_ms)) {
      fprintf(stderr, "gpu-host: IDROID_PRESENT_WAIT_MS takes a positive number of milliseconds\n");
      return 2;
    }
  }
  if (present_wait_ms <= 0) {
    const char* name = getenv("IDROID_VULKAN_DRIVER_NAME");
    present_wait_ms = name && !strcmp(name, "libvulkan_panfrost.so")
        ? kPresentDrawnPanVkMs : kPresentDrawnMs;
  }
  const char* path = argv[arg];
  if ((driver || adapt || extension_filter_requested()) && !use_driver(driver, adapt)) return 1;
  signal(SIGPIPE, SIG_IGN);
  sockaddr_un addr = {};
  addr.sun_family = AF_UNIX;
  const size_t len = strlen(path);
  if (len == 0 || len >= sizeof addr.sun_path) {
    say("a socket name of %zu bytes", len);
    return 2;
  }
  memcpy(addr.sun_path, path, len);
  socklen_t addr_len = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + len);
  if (path[0] == '@')
    addr.sun_path[0] = 0;
  else
    unlink(path);
  int listener = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  if (listener < 0 || bind(listener, reinterpret_cast<sockaddr*>(&addr), addr_len) != 0 ||
      listen(listener, 64) != 0) {
    say("cannot listen on %s: %s", path, strerror(errno));
    return 1;
  }
  sigset_t dump_set;
  sigemptyset(&dump_set);
  sigaddset(&dump_set, SIGUSR1);
  sigaddset(&dump_set, SIGUSR2);
  pthread_sigmask(SIG_BLOCK, &dump_set, nullptr);
  threads::install();
  start_binder_pool();
  static Host host;
  static DisplayOut display(say);
  host.set_present_drawn_ms(present_wait_ms);
  if (relay && !display.start(mode_width, mode_height, relay)) relay = nullptr;
  if (!host.start(relay ? &display : nullptr, surface_ram_mib << 20)) return 1;
  started.store(true);
  std::thread([dump_set] {
    for (int sig;;)
      if (sigwait(&dump_set, &sig) == 0) {
        if (sig == SIGUSR2) threads::dump_all();
        else host.dump();
      }
  }).detach();
  say("listening on %s", path);
  pollfd wake[] = {{listener, POLLIN, 0}, {host.placement_fd(), POLLIN, 0}};
  for (;;) {
    if (poll(wake, 2, -1) < 0) {
      if (errno == EINTR) continue;
      say("poll: %s", strerror(errno));
      return 1;
    }
    if (wake[1].revents & POLLIN) host.refresh_placement();
    if (wake[1].revents & (POLLERR | POLLHUP | POLLNVAL)) wake[1].fd = -1;
    if (!wake[0].revents) continue;
    int fd = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
    if (fd < 0) {
      if (errno == EINTR || errno == EAGAIN) continue;
      say("accept: %s", strerror(errno));
      return 1;
    }
    static std::atomic<uint32_t> client_seq{0};
    uint32_t id = client_seq.fetch_add(1, std::memory_order_relaxed);
    std::thread([fd, id] {
      char name[16];
      snprintf(name, sizeof name, "gpu-client-%u", id);
      pthread_setname_np(pthread_self(), name);
      host.boost_client_thread(name);
      host.serve(fd);
    }).detach();
  }
}
