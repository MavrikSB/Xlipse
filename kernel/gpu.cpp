// SPDX-License-Identifier: GPL-3.0-or-later

#include "gpu.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <initializer_list>
#include <map>
#include <mutex>
#include <new>
#include <string_view>

#include "fileport.h"
#include "gpu_link.h"
#include "iosurface.h"
#include "log.h"
#include "memobj.h"
#include "path.h"
#include "pidfd.h"
#include "shm.h"
#include "signals.h"
#include "vm.h"

namespace idroid { extern char g_exe_path[1024]; }

namespace idroid::gpu {
namespace {

constexpr int32_t kIOReturnBadArgument = static_cast<int32_t>(0xE00002C2);
constexpr int32_t kIOReturnUnsupported = static_cast<int32_t>(0xE00002C7);
constexpr int32_t kIOReturnNoMemory = static_cast<int32_t>(0xE00002BD);
constexpr int32_t kIOReturnNoResources = static_cast<int32_t>(0xE00002BE);
constexpr int32_t kIOReturnNotOpen = static_cast<int32_t>(0xE00002CD);
constexpr int32_t kIOReturnExclusiveAccess = static_cast<int32_t>(0xE00002C5);
constexpr int32_t kIOReturnNotReady = static_cast<int32_t>(0xE00002D8);
constexpr int32_t kIOReturnAborted = static_cast<int32_t>(0xE00002EB);

constexpr uint32_t kIOGPUDeviceClient = 1;
constexpr uint32_t kIOGPUSelConfig = 0, kIOGPUSelDeviceInfo = 2;
constexpr uint32_t kIOGPUConfigSize = 0x40, kIOGPUDeviceInfoSize = 0x218;
constexpr uint32_t kIOGPUConfigSharedMemory = 0x20;
constexpr uint32_t kIOGPUTrapBackgroundAppRole = 13;

constexpr uint32_t kRgfxClient = 0x52474658;
constexpr uint32_t kRgfxSelectorMap = 1;
constexpr uint32_t kRgfxSelFeatures = 3;
constexpr uint32_t kRgfxSelOpenContext = 0x100;
constexpr uint32_t kRgfxSelFree = 0x102;
constexpr uint32_t kRgfxSelWaitCompletions = 0x107;
constexpr uint32_t kRgfxSelSurfaceBlock = 0x109;
constexpr uint32_t kRgfxSelDeviceInfo = 0x10b;
constexpr uint32_t kRgfxWireVersion = 3;
constexpr uint64_t kRgfxAllocationsOffset = 4ull << 20;
constexpr uint32_t kRgfxContextObjIdShift = 40;
constexpr uint64_t kRgfxContextVaBase = 1ull << 46;
constexpr uint64_t kRgfxContextVaSpan = 1ull << 41;
constexpr uint64_t kRgfxFeaturesUnasked = 7;
constexpr uint32_t kContexts = 32;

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
static_assert(sizeof(Record) == 48);
constexpr uint32_t kRecordMagic = 0x56444749;

bool g_present = false;
constexpr int kMaxKept = 16;
char g_kept[kMaxKept][64];
int g_nkept = 0;
const char* g_allowed[kMaxKept];
int g_nallowed = 0;
Record g_record;
std::vector<uint8_t> g_info;

constexpr uint32_t kSurfaceRowsLeast = 64;
constexpr uint32_t kSurfaceRowsMost = 4096;
constexpr uint32_t kDeviceInfoVersion = 3;
constexpr size_t kDeviceInfoArchNameLenAt = 8;
constexpr size_t kDeviceInfoRowAlignmentAt = 0x454;
constexpr size_t kDeviceInfoArchNameAt = 0x458 + 256;
constexpr size_t kDeviceInfoArchNameMax = 64;
uint32_t g_surface_rows = kSurfaceRowsLeast;
uint32_t g_vendor_id = 0, g_device_id = 0;

bool parse_hex_u32(std::string_view s, uint32_t* out) {
  if (s.empty() || s.size() > 8) return false;
  uint32_t v = 0;
  for (char c : s) {
    uint32_t d;
    if (c >= '0' && c <= '9') d = static_cast<uint32_t>(c - '0');
    else if (c >= 'a' && c <= 'f') d = static_cast<uint32_t>(c - 'a' + 10);
    else if (c >= 'A' && c <= 'F') d = static_cast<uint32_t>(c - 'A' + 10);
    else return false;
    v = (v << 4) | d;
  }
  *out = v;
  return true;
}

bool parse_pci_ids(const std::vector<uint8_t>& info, uint32_t info_size,
                   uint32_t* vendor_out, uint32_t* device_out) {
  *vendor_out = 0;
  *device_out = 0;
  if (info_size < kDeviceInfoArchNameAt + kDeviceInfoArchNameMax || info.size() < info_size)
    return false;
  uint32_t version = 0, len = 0;
  memcpy(&version, info.data(), sizeof version);
  memcpy(&len, info.data() + kDeviceInfoArchNameLenAt, sizeof len);
  if (version != kDeviceInfoVersion || len <= 7 || len > kDeviceInfoArchNameMax) return false;
  std::string_view arch(reinterpret_cast<const char*>(info.data() + kDeviceInfoArchNameAt), len);
  if (!arch.starts_with("vulkan_")) return false;
  arch.remove_prefix(7);
  size_t sep = arch.find('_');
  if (sep == std::string_view::npos) return false;
  uint32_t vendor = 0, device = 0;
  if (!parse_hex_u32(arch.substr(0, sep), &vendor) || vendor == 0) return false;
  arch.remove_prefix(sep + 1);
  size_t end = arch.find('_');
  if (!parse_hex_u32(end == std::string_view::npos ? arch : arch.substr(0, end), &device))
    return false;
  *vendor_out = vendor;
  *device_out = device;
  return true;
}

uint32_t row_alignment_of(const std::vector<uint8_t>& info, uint32_t info_size) {
  uint32_t version = 0, host = 0;
  if (info_size < kDeviceInfoRowAlignmentAt + sizeof host || info.size() < info_size) return kSurfaceRowsLeast;
  memcpy(&version, info.data(), sizeof version);
  memcpy(&host, info.data() + kDeviceInfoRowAlignmentAt, sizeof host);
  const bool power = host != 0 && (host & (host - 1)) == 0;
  if (version != kDeviceInfoVersion || !power || host <= kSurfaceRowsLeast || host > kSurfaceRowsMost)
    return kSurfaceRowsLeast;
  return host;
}

struct Table {
  shm::Lock lock;
  int32_t holder[kContexts];
};
Table* g_table = nullptr;

std::mutex g_lock;
int g_slot = -1;
uint64_t g_window = 0;
std::atomic<uint32_t> g_closes{0};

void give_back() {
  if (g_slot < 0) return;
  shm::Hold hold(g_table->lock);
  if (g_table->holder[g_slot] == getpid()) g_table->holder[g_slot] = 0;
  g_slot = -1;
}

bool adopt(const char* from, const std::vector<uint8_t>& bytes) {
  Record r{};
  bool ok = bytes.size() >= sizeof r;
  if (ok) {
    memcpy(&r, bytes.data(), sizeof r);
    ok = r.magic == kRecordMagic && r.device_info_size != 0 && r.device_info_size <= (1u << 20) &&
         r.video_caps_size <= (1u << 20) &&
         bytes.size() == sizeof r + r.device_info_size + r.video_caps_size;
  }
  if (!ok) {
    logf("ikernel: %s: not a device record", from);
    return false;
  }
  if (r.wire_version != kRgfxWireVersion) {
    logf("ikernel: %s: the device speaks wire version %u, this kernel %u", from, r.wire_version,
         kRgfxWireVersion);
    return false;
  }
  if (r.region_size < kRgfxAllocationsOffset || (r.region_size & (r.region_size - 1)) != 0 ||
      r.region_size > (4ull << 30)) {
    logf("ikernel: %s: a region of %llu bytes", from, (unsigned long long)r.region_size);
    return false;
  }
  g_record = r;
  g_info.assign(bytes.begin() + sizeof r, bytes.end());
  g_present = true;
  g_surface_rows = row_alignment_of(g_info, r.device_info_size);
  parse_pci_ids(g_info, r.device_info_size, &g_vendor_id, &g_device_id);
  if (g_surface_rows > kSurfaceRowsLeast)
    logf("ikernel: IOSurface aligns the bytes per row and plane offsets it works out to %u, as the "
         "GPU's host takes linear images in place", g_surface_rows);
  return true;
}

std::string g_host;
std::atomic<uint32_t>* g_refusals = nullptr;
int g_host_pidfd = -1;
pid_t g_host_pid = -1;

std::mutex g_plain_lock;
std::vector<int> g_plain;
std::vector<int> g_plain_all;

std::mutex g_ram_lock;
int g_ram_fd = -1;
uint64_t g_ram_size = 0;
bool g_ram_polling = false;
dev_t g_ram_dev;
ino_t g_ram_ino;

bool owns_low_ram_fd() {
  struct stat st;
  return g_ram_fd >= 0 && !fstat(g_ram_fd, &st) && st.st_dev == g_ram_dev && st.st_ino == g_ram_ino;
}

uint64_t g_client = 0, g_key = 0;
int g_region_fd = -1;
std::vector<int> g_idle, g_busy;
std::vector<int> g_connecting;
std::mutex g_connect_lock;
uint32_t g_generation = 0;
std::map<uint64_t, uint64_t> g_blocks;
int g_opens = 0;

struct CallStats {
  uint64_t since_us = 0, calls = 0, calls_us = 0, submits = 0, submits_us = 0, longest_us = 0, failed = 0;
  uint32_t longest_selector = 0;
};
std::mutex g_calls_lock;
CallStats g_calls;

void note_call(uint32_t selector, int32_t result, uint64_t now_us, uint64_t us) {
  CallStats report;
  {
    std::lock_guard<std::mutex> hold(g_calls_lock);
    auto& s = g_calls;
    if (!s.since_us) s.since_us = now_us;
    ++s.calls;
    s.calls_us += us;
    if (result != 0) ++s.failed;
    if (selector == 0x105) ++s.submits, s.submits_us += us;
    if (s.calls == 1 || us > s.longest_us) {
      s.longest_us = us;
      s.longest_selector = selector;
    }
    if (now_us < s.since_us || now_us - s.since_us < 1000000) return;
    report = s;
    s = {};
    s.since_us = now_us;
  }
  logf("gpu calls: %llu in %llu ms took %.1f ms (longest %.1f); of them %llu creates and destroys, %.1f ms; "
       "host pid %d, longest selector %#x, %llu failed",
       (unsigned long long)report.calls, (unsigned long long)((now_us - report.since_us) / 1000),
       report.calls_us / 1e3, report.longest_us / 1e3, (unsigned long long)report.submits,
       report.submits_us / 1e3, getpid(), report.longest_selector, (unsigned long long)report.failed);
}

bool connect_host(int fd) {
  sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  const size_t len = g_host.size();
  memcpy(addr.sun_path, g_host.data(), len);
  if (g_host[0] == '@') addr.sun_path[0] = 0;
  return connect(fd, reinterpret_cast<sockaddr*>(&addr),
                 static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + len)) == 0;
}

int dial() {
  int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
  if (fd >= 0 && !connect_host(fd)) {
    const int error = errno;
    ::close(fd);
    errno = error;
    return -1;
  }
  return fd;
}

bool exchange(int fd, const gpulink::Request& rq, const void* struct_in, gpulink::Reply& rp,
              std::vector<uint8_t>& bytes, int* passed = nullptr, bool* submitted = nullptr) {
  iovec out[2] = {{const_cast<gpulink::Request*>(&rq), sizeof rq},
                  {const_cast<void*>(struct_in), rq.struct_in_size}};
  msghdr msg{};
  msg.msg_iov = out;
  msg.msg_iovlen = rq.struct_in_size ? 2 : 1;
  ssize_t n;
  do n = sendmsg(fd, &msg, MSG_NOSIGNAL);
  while (n < 0 && errno == EINTR && !thread_ending());
  if (n != static_cast<ssize_t>(sizeof rq + rq.struct_in_size)) return false;
  if (submitted) *submitted = true;
  const bool small_reply = rq.op != gpulink::kHello && rq.struct_out_max <= 256;
  alignas(gpulink::Reply) uint8_t small_buf[sizeof rp + 256];
  uint8_t* recv_buf = small_buf;
  size_t recv_cap = sizeof small_buf;
  if (!small_reply) {
    static thread_local std::vector<uint8_t> tls_large_buf;
    constexpr size_t want = sizeof rp + gpulink::kStructMax;
    if (tls_large_buf.size() < want) tls_large_buf.resize(want);
    recv_buf = tls_large_buf.data();
    recv_cap = want;
  }
  iovec in = {recv_buf, recv_cap};
  alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))];
  msghdr reply{};
  reply.msg_iov = &in;
  reply.msg_iovlen = 1;
  reply.msg_control = control;
  reply.msg_controllen = sizeof control;
  do n = recvmsg(fd, &reply, MSG_CMSG_CLOEXEC);
  while (n < 0 && errno == EINTR && !thread_ending());
  if (n < 0) return false;
  int got = -1;
  bool cmsg_bad = false;
  for (cmsghdr* cm = CMSG_FIRSTHDR(&reply); cm; cm = CMSG_NXTHDR(&reply, cm)) {
    if (cm->cmsg_level != SOL_SOCKET || cm->cmsg_type != SCM_RIGHTS) continue;
    if (cm->cmsg_len < CMSG_LEN(0)) {
      cmsg_bad = true;
      continue;
    }
    const size_t count = (cm->cmsg_len - CMSG_LEN(0)) / sizeof(int);
    for (size_t i = 0; i < count; ++i) {
      int fd_in = -1;
      memcpy(&fd_in, CMSG_DATA(cm) + i * sizeof(int), sizeof fd_in);
      if (got < 0) got = fd_in;
      else if (fd_in >= 0) {
        ::close(fd_in);
        cmsg_bad = true;
      }
    }
  }
  bool ok = n >= static_cast<ssize_t>(sizeof rp) && !cmsg_bad &&
            (reply.msg_flags & (MSG_TRUNC | MSG_CTRUNC)) == 0;
  if (ok) {
    memcpy(&rp, recv_buf, sizeof rp);
    ok = sizeof rp + rp.struct_out_size == static_cast<size_t>(n) && rp.scalars_out <= gpulink::kScalars;
  }
  if (ok) {
    if (rp.struct_out_size) bytes.assign(recv_buf + sizeof rp, recv_buf + n);
    else bytes.clear();
  }
  if (ok && passed) *passed = got;
  else if (got >= 0) ::close(got);
  return ok;
}

int take_connection(uint32_t* generation, uint64_t* owner, bool require_open) {
  {
    std::lock_guard<std::mutex> hold(g_lock);
    if (require_open && g_opens == 0) return -2;
    *generation = g_generation;
    if (!g_idle.empty()) {
      int fd = g_idle.back();
      g_idle.pop_back();
      g_busy.push_back(fd);
      *owner = g_client;
      return fd;
    }
  }
  std::lock_guard<std::mutex> making(g_connect_lock);
  uint64_t client = 0, key = 0;
  {
    std::lock_guard<std::mutex> hold(g_lock);
    if (*generation != g_generation) return -2;
    if (!g_idle.empty()) {
      int fd = g_idle.back();
      g_idle.pop_back();
      g_busy.push_back(fd);
      *owner = g_client;
      return fd;
    }
    client = g_client;
    key = g_key;
  }
  const int fd = dial();
  if (fd < 0) {
    const int error = errno;
    if (error == ECONNREFUSED) {
      const uint32_t count = g_refusals->fetch_add(1, std::memory_order_relaxed) + 1;
      if (std::has_single_bit(count))
        logf("ikernel: the GPU's host at %s is gone (errno %d), refusals so far: %u", g_host.c_str(), error, count);
    } else {
      logf("ikernel: the GPU's host at %s is gone (errno %d)", g_host.c_str(), error);
    }
    return -1;
  }
  {
    std::lock_guard<std::mutex> hold(g_lock);
    if (*generation != g_generation) {
      ::close(fd);
      return -2;
    }
    g_connecting.push_back(fd);
  }
  gpulink::Request rq{};
  rq.magic = gpulink::kMagic;
  rq.op = client ? gpulink::kAttach : gpulink::kOpen;
  rq.client = client;
  rq.key = key;
  gpulink::Reply rp{};
  std::vector<uint8_t> bytes;
  int region = -1;
  const bool answered = exchange(fd, rq, nullptr, rp, bytes, &region);
  std::lock_guard<std::mutex> hold(g_lock);
  auto it = std::find(g_connecting.begin(), g_connecting.end(), fd);
  if (it != g_connecting.end()) g_connecting.erase(it);
  if (!answered || rp.result != 0 || (!client && (region < 0 || !rp.client))) {
    if (region >= 0) ::close(region);
    ::close(fd);
    return -1;
  }
  if (*generation != g_generation) {
    if (region >= 0) ::close(region);
    ::close(fd);
    return -2;
  }
  g_refusals->store(0, std::memory_order_relaxed);
  if (!g_client) {
    g_client = rp.client;
    g_key = rp.key;
    g_region_fd = region;
  } else if (region >= 0) {
    ::close(region);
  }
  g_busy.push_back(fd);
  *owner = g_client;
  return fd;
}

void give_connection(int fd, uint32_t generation, bool good) {
  std::lock_guard<std::mutex> hold(g_lock);
  auto it = std::find(g_busy.begin(), g_busy.end(), fd);
  if (it != g_busy.end()) {
    *it = g_busy.back();
    g_busy.pop_back();
  }
  if (good && generation == g_generation) g_idle.push_back(fd);
  else ::close(fd);
}

void end_client() {
  for (int fd : g_idle) ::close(fd);
  g_idle.clear();
  for (int fd : g_busy) shutdown(fd, SHUT_RDWR);
  for (int fd : g_connecting) shutdown(fd, SHUT_RDWR);
  g_connecting.clear();
  if (g_region_fd >= 0) ::close(g_region_fd);
  g_region_fd = -1;
  g_client = g_key = 0;
  g_blocks.clear();
  g_generation++;
}

struct GonePorts {
  shm::Lock lock;
  uint32_t count;
  uint64_t names[512];
};
GonePorts* g_gone = nullptr;

int32_t plain_call(int fd, gpulink::Op op, std::initializer_list<uint64_t> in, uint64_t* out0 = nullptr) {
  gpulink::Request rq{};
  rq.magic = gpulink::kMagic;
  rq.op = op;
  for (uint64_t v : in) rq.in[rq.scalars_in++] = v;
  if (op == gpulink::kSurfaceClientGone) rq.scalars_out = 1;
  gpulink::Reply rp{};
  std::vector<uint8_t> bytes;
  if (!exchange(fd, rq, nullptr, rp, bytes)) return kIOReturnNotReady;
  if (op == gpulink::kSurfaceClientGone && (rp.scalars_out != 1 || rp.struct_out_size))
    return kIOReturnNotReady;
  if (out0) *out0 = rp.out[0];
  return rp.result;
}

void close_plain() {
  for (int fd : g_plain_all) ::close(fd);
  g_plain_all.clear();
  g_plain.clear();
}

constexpr size_t kMaxIdlePlain = 1;

void give_plain(int fd, bool good) {
  std::lock_guard<std::mutex> hold(g_plain_lock);
  if (good && fd >= fileport::kPrivate && g_plain.size() < kMaxIdlePlain) {
    g_plain.push_back(fd);
    return;
  }
  std::erase(g_plain_all, fd);
  ::close(fd);
}

int prefer_private(int fd) {
  if (fd >= fileport::kPrivate) return fd;
  const int high = fcntl(fd, F_DUPFD_CLOEXEC, fileport::kPrivate);
  if (high < 0) return fd;
  ::close(fd);
  return high;
}

int take_plain() {
  int fd;
  {
    std::lock_guard<std::mutex> hold(g_plain_lock);
    if (!g_plain.empty()) {
      fd = g_plain.back();
      g_plain.pop_back();
      return fd;
    }
    fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    fd = prefer_private(fd);
    g_plain_all.push_back(fd);
  }
  if (connect_host(fd)) return fd;
  give_plain(fd, false);
  return -1;
}

int32_t any_call(gpulink::Op op, std::initializer_list<uint64_t> in, uint64_t* out0 = nullptr) {
  if (g_host.empty()) return kIOReturnUnsupported;
  const int fd = take_plain();
  if (fd < 0) return kIOReturnNotReady;
  const int32_t r = plain_call(fd, op, in, out0);
  give_plain(fd, r != kIOReturnNotReady);
  return r;
}

void tell_gone_ports() {
  if (!g_gone) return;
  std::vector<uint64_t> names;
  {
    shm::Hold hold(g_gone->lock);
    if (!g_gone->count) return;
    names.assign(g_gone->names, g_gone->names + g_gone->count);
    g_gone->count = 0;
  }
  int fd = -1;
  for (uint64_t name : names) {
    if (fd < 0) fd = take_plain();
    if (fd < 0) return;
    if (plain_call(fd, gpulink::kEventUnname, {name}) == kIOReturnNotReady) {
      give_plain(fd, false);
      fd = -1;
    }
  }
  if (fd >= 0) give_plain(fd, true);
}

int32_t host_method(uint32_t selector, std::span<const uint64_t> in, const std::string& struct_in,
                    uint64_t struct_out_max, std::span<uint64_t> out,
                    std::vector<uint8_t>& struct_out, gpulink::Op op = gpulink::kMethod,
                    bool require_open = false, uint64_t* unconfirmed = nullptr) {
  const bool bad_args = in.size() > gpulink::kScalars || out.size() > gpulink::kScalars ||
                        struct_in.size() > gpulink::kStructMax;
  const bool need_surface_prep =
      !bad_args && selector == kRgfxSelSurfaceBlock && in.size() == 6 && op == gpulink::kMethod;
  if (require_open && (bad_args || need_surface_prep)) {
    std::lock_guard<std::mutex> hold(g_lock);
    if (g_opens == 0) return kIOReturnNotOpen;
  }
  if (bad_args) return kIOReturnBadArgument;
  if (need_surface_prep) {
    shm::QuiesceGuard quiesce;
    uint64_t at = 0, length = 0;
    if (!iosurface::pages_for_gpu(static_cast<uint32_t>(in[4]), in[0], in[1], &at, &length))
      return kIOReturnUnsupported;
    const uint64_t more[] = {in[0], in[1], in[2], in[3], in[4], in[5], at, length};
    uint64_t client = 0;
    const int32_t result = host_method(selector, more, struct_in, struct_out_max, out, struct_out,
                                       op, require_open, &client);
    iosurface::registration_done(static_cast<uint32_t>(in[4]), client);
    return result;
  }
  if (selector == kRgfxSelFree && in.size() == 1) {
    std::lock_guard<std::mutex> hold(g_lock);
    if (require_open && g_opens == 0) return kIOReturnNotOpen;
    auto it = g_blocks.find(in[0]);
    if (it != g_blocks.end()) {
      if (g_window) {
        mmap(reinterpret_cast<void*>(g_window + it->first), it->second, PROT_NONE,
             MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0);
        memobj::bump_maps_gen();
      }
      g_blocks.erase(it);
    }
  }
  uint32_t generation = 0;
  uint64_t owner = 0;
  int fd = take_connection(&generation, &owner, require_open);
  if (fd == -2) return kIOReturnNotOpen;
  if (fd < 0) return kIOReturnNotReady;
  gpulink::Request rq{};
  rq.magic = gpulink::kMagic;
  rq.op = op;
  rq.selector = selector;
  rq.scalars_in = static_cast<uint32_t>(in.size());
  rq.scalars_out = static_cast<uint32_t>(out.size());
  rq.struct_in_size = static_cast<uint32_t>(struct_in.size());
  rq.struct_out_max = struct_out_max;
  for (size_t i = 0; i < in.size(); ++i) rq.in[i] = in[i];
  gpulink::Reply rp{};
  bool submitted = false;
  const bool answered = exchange(fd, rq, struct_in.data(), rp, struct_out, nullptr, &submitted);
  if (unconfirmed && submitted && (!answered || rp.result == kIOReturnAborted))
    *unconfirmed = owner;
  give_connection(fd, generation, answered);
  if (!answered) {
    struct_out.clear();
    return selector == kRgfxSelWaitCompletions ? kIOReturnNotOpen : kIOReturnAborted;
  }
  for (size_t i = 0; i < out.size(); ++i) out[i] = rp.out[i];
  if (struct_out.size() > struct_out_max) struct_out.resize(struct_out_max);
  if (rp.result != 0) return rp.result;
  if (selector != kRgfxSelOpenContext && rp.map_size == 0) return 0;
  std::lock_guard<std::mutex> hold(g_lock);
  if (generation != g_generation) return kIOReturnNotOpen;
  if (selector == kRgfxSelOpenContext) {
    if (!g_window) g_window = vm::allocate(g_record.region_size);
    if (!g_window) return kIOReturnNoMemory;
    if (out.size() > 4) {
      out[3] = g_window;
      out[4] = g_record.region_size;
    }
  }
  if (rp.map_size != 0) {
    if (!g_window || rp.map_offset > g_record.region_size ||
        rp.map_size > g_record.region_size - rp.map_offset ||
        mmap(reinterpret_cast<void*>(g_window + rp.map_offset), rp.map_size, PROT_READ | PROT_WRITE,
             MAP_SHARED | MAP_FIXED, g_region_fd, static_cast<off_t>(rp.map_offset)) == MAP_FAILED) {
      logf("ikernel: no mapping of the GPU region's block at %#llx (%llu bytes, errno %d)",
           (unsigned long long)rp.map_offset, (unsigned long long)rp.map_size, errno);
      return kIOReturnNoMemory;
    }
    g_blocks[rp.map_offset] = rp.map_size;
    memobj::bump_maps_gen();
  }
  return 0;
}

}

bool use_record(const char* host_path) {
  int fd = ::open(host_path, O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    logf("ikernel: --gpu-record %s: errno %d", host_path, errno);
    return false;
  }
  std::vector<uint8_t> bytes((2u << 20) + sizeof(Record) + 1);
  ssize_t n = read(fd, bytes.data(), bytes.size());
  ::close(fd);
  bytes.resize(n > 0 ? static_cast<size_t>(n) : 0);
  if (!adopt(host_path, bytes)) return false;
  g_table = shm::make<Table>();
  return true;
}

bool use_host(const char* socket_path) {
  g_host = socket_path;
  if (g_host.empty() || g_host.size() >= sizeof(sockaddr_un{}.sun_path)) {
    logf("ikernel: --gpu %s: not a socket's name", socket_path);
    g_host.clear();
    return false;
  }
  int fd = dial();
  if (fd < 0) {
    logf("ikernel: --gpu %s: no host there (errno %d)", socket_path, errno);
    g_host.clear();
    return false;
  }
  gpulink::Request rq{};
  rq.magic = gpulink::kMagic;
  rq.op = gpulink::kHello;
  gpulink::Reply rp{};
  std::vector<uint8_t> bytes;
  const bool ok = exchange(fd, rq, nullptr, rp, bytes) && rp.result == 0 && adopt(socket_path, bytes);
  ucred peer{};
  socklen_t len = sizeof peer;
  if (ok && getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &len) == 0 && peer.pid > 0) {
    g_host_pid = peer.pid;
    const int pfd = pidfd::open(peer.pid);
    if (pfd >= fileport::kPrivate) {
      g_host_pidfd = pfd;
    } else if (pfd >= 0) {
      g_host_pidfd = fcntl(pfd, F_DUPFD_CLOEXEC, fileport::kPrivate);
      ::close(pfd);
    }
  }
  ::close(fd);
  if (!ok) {
    logf("ikernel: --gpu %s: the host gave no device", socket_path);
    g_host.clear();
  }
  if (ok) {
    g_gone = shm::make<GonePorts>();
    g_refusals = shm::make<std::atomic<uint32_t>>();
  }
  return ok;
}

bool present() { return g_present; }
bool pci_ids(uint32_t* vendor_id, uint32_t* device_id) {
  if (!g_present || g_vendor_id == 0) return false;
  if (vendor_id) *vendor_id = g_vendor_id;
  if (device_id) *device_id = g_device_id;
  return true;
}
bool is_host_pidfd(int fd) { return fd >= 0 && fd == g_host_pidfd; }
bool has_host() {
  if (!g_present || g_host.empty() || g_host_pid <= 0) return false;
  if (g_host_pidfd < 0) return kill(g_host_pid, 0) == 0 || errno == EPERM;
  pollfd peer{g_host_pidfd, POLLIN, 0};
  int n;
  do {
    n = poll(&peer, 1, 0);
  } while (n < 0 && errno == EINTR);
  return n == 0;
}

uint32_t surface_row_alignment() { return g_surface_rows; }

void write_corevideo_alignment() {
  const char* root = path::root();
  if (!root || !*root) return;
  char dir[path::kMax], file[path::kMax + 64], fresh[path::kMax + 80];
  int dlen = snprintf(dir, sizeof dir, "%s/private/var/preferences", root);
  if (dlen < 0 || static_cast<size_t>(dlen) >= sizeof dir) return;
  int flen = snprintf(file, sizeof file, "%s/com.apple.corevideo.plist", dir);
  if (flen < 0 || static_cast<size_t>(flen) >= sizeof file) return;
  int nlen = snprintf(fresh, sizeof fresh, "%s.new", file);
  if (nlen < 0 || static_cast<size_t>(nlen) >= sizeof fresh) return;
  char plist[512];
  const int n = snprintf(plist, sizeof plist,
                         "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                         "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
                         "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                         "<plist version=\"1.0\">\n<dict>\n"
                         "\t<key>corevideo_minimum_alignment</key>\n\t<integer>%u</integer>\n"
                         "</dict>\n</plist>\n",
                         g_surface_rows);
  if (n <= 0 || static_cast<size_t>(n) >= sizeof plist) return;
  if (int fd = ::open(file, O_RDONLY | O_CLOEXEC); fd >= 0) {
    char have[sizeof plist];
    const ssize_t got = read(fd, have, sizeof have);
    ::close(fd);
    if (got == n && memcmp(have, plist, n) == 0) return;
  }
  mkdir(dir, 0755);
  int fd = ::open(fresh, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
  bool ok = fd >= 0;
  size_t off = 0;
  while (ok && off < static_cast<size_t>(n)) {
    ssize_t w = write(fd, plist + off, static_cast<size_t>(n) - off);
    if (w < 0) {
      if (errno == EINTR) continue;
      ok = false;
      break;
    }
    if (w == 0) {
      ok = false;
      break;
    }
    off += static_cast<size_t>(w);
  }
  if (fd >= 0) ok = ::close(fd) == 0 && ok;
  if (ok) ok = rename(fresh, file) == 0;
  if (!ok) {
    logf("ikernel: cannot write %s (errno %d)", file, errno);
    unlink(fresh);
    return;
  }
  logf("ikernel: CoreVideo aligns its buffers' rows to %u bytes (corevideo_minimum_alignment)",
       g_surface_rows);
}

void keep_from(const char* program) {
  if (g_nkept < kMaxKept) snprintf(g_kept[g_nkept++], sizeof g_kept[0], "%s", program);
}

void allow_only(const char* program) {
  if (g_nallowed < kMaxKept) g_allowed[g_nallowed++] = program;
}

bool restricted() { return g_nallowed != 0; }

bool kept_from(const char* program) {
  for (int i = 0; i < g_nkept; ++i)
    if (strcmp(g_kept[i], program) == 0) return true;
  for (int i = 0; i < g_nallowed; ++i)
    if (strcmp(g_allowed[i], program) == 0) return false;
  return restricted();
}

bool kept_from_here() {
  const char* base = strrchr(g_exe_path, '/');
  return kept_from(base ? base + 1 : g_exe_path);
}

int32_t open(uint32_t type) {
  if (!g_present) return kIOReturnUnsupported;
  if (type == kRgfxClient) {
    std::lock_guard<std::mutex> hold(g_lock);
    g_opens++;
    return 0;
  }
  if ((type & 0xffff) == kIOGPUDeviceClient || (type & 0xffff) == 5) return 0;
  return kIOReturnUnsupported;
}

void close(uint32_t type) {
  if (type != kRgfxClient) return;
  std::lock_guard<std::mutex> hold(g_lock);
  if (g_opens > 0) g_opens--;
  if (!g_host.empty()) {
    if (g_opens > 0) return;
    end_client();
    if (g_window) vm::release(g_window, g_record.region_size);
    g_window = 0;
    return;
  }
  if (g_slot < 0) return;
  give_back();
  if (g_window) vm::release(g_window, g_record.region_size);
  g_window = 0;
  g_closes.fetch_add(1);
  shm::wake_all(&g_closes);
}

void reset() {
  {
    std::lock_guard<std::mutex> hold(g_calls_lock);
    g_calls = {};
  }
  std::lock_guard<std::mutex> hold(g_lock);
  g_opens = 0;
  g_window = 0;
  if (!g_host.empty()) {
    end_client();
    return;
  }
  give_back();
}

void before_fork() {
  g_plain_lock.lock();
  g_ram_lock.lock();
}

void after_fork(bool child) {
  g_ram_lock.unlock();
  if (child) close_plain();
  g_plain_lock.unlock();
}

void reset_after_fork() {
  new (&g_lock) std::mutex();
  new (&g_connect_lock) std::mutex();
  new (&g_plain_lock) std::mutex();
  close_plain();
  new (&g_ram_lock) std::mutex();
  if (g_ram_fd < fileport::kPrivate) {
    if (owns_low_ram_fd()) ::close(g_ram_fd);
    g_ram_fd = -1;
    g_ram_size = 0;
  }
  new (&g_calls_lock) std::mutex();
  g_calls = {};
  if (g_host.empty()) {
    give_back();
  } else {
    for (int fd : g_idle) ::close(fd);
    for (int fd : g_busy) ::close(fd);
    for (int fd : g_connecting) ::close(fd);
    g_idle.clear();
    g_busy.clear();
    g_connecting.clear();
    if (g_region_fd >= 0) ::close(g_region_fd);
    g_region_fd = -1;
    g_client = g_key = 0;
    g_blocks.clear();
  }
  if (g_window) vm::release(g_window, g_record.region_size);
  g_window = 0;
  g_opens = 0;
}

int32_t method(uint32_t type, uint32_t selector, std::span<const uint64_t> in,
               const std::string& struct_in, uint64_t struct_out_max, std::span<uint64_t> out,
               std::vector<uint8_t>& struct_out) {
  struct_out.clear();
  if (!g_present) return kIOReturnUnsupported;

  if (type != kRgfxClient) {
    if (!in.empty() || !out.empty() || !struct_in.empty()) return kIOReturnUnsupported;
    if (selector == kIOGPUSelDeviceInfo && struct_out_max == kIOGPUDeviceInfoSize) {
      struct_out.assign(kIOGPUDeviceInfoSize, 0);
      return 0;
    }
    if (selector == kIOGPUSelConfig && struct_out_max == kIOGPUConfigSize) {
      struct_out.assign(kIOGPUConfigSize, 0);
      memcpy(struct_out.data() + kIOGPUConfigSharedMemory, &g_record.region_size, 8);
      return 0;
    }
    return kIOReturnUnsupported;
  }

  if (!g_host.empty()) {
    if (!log_on(Log::kFrames) || selector == kRgfxSelWaitCompletions)
      return host_method(selector, in, struct_in, struct_out_max, out, struct_out, gpulink::kMethod,
                         true);
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    const int32_t r =
        host_method(selector, in, struct_in, struct_out_max, out, struct_out, gpulink::kMethod, true);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    const uint64_t us = static_cast<uint64_t>((t1.tv_sec - t0.tv_sec) * 1000000ll + (t1.tv_nsec - t0.tv_nsec) / 1000);
    const uint64_t now_us = static_cast<uint64_t>(t1.tv_sec) * 1000000ull + static_cast<uint64_t>(t1.tv_nsec) / 1000;
    note_call(selector, r, now_us, us);
    return r;
  }

  switch (selector) {
    case kRgfxSelFeatures:
      if (!in.empty() || out.size() != 3) return kIOReturnBadArgument;
      out[0] = (g_record.features & kRgfxFeaturesUnasked) | (g_record.taken & ~kRgfxFeaturesUnasked);
      out[1] = 0;
      out[2] = kRgfxSelectorMap;
      return 0;
    case kRgfxSelDeviceInfo:
      if (!in.empty() || !struct_in.empty()) return kIOReturnBadArgument;
      if (struct_out_max != g_record.device_info_size && struct_out_max != g_info.size())
        return kIOReturnBadArgument;
      struct_out.assign(g_info.begin(), g_info.begin() + static_cast<ptrdiff_t>(struct_out_max));
      return 0;
    case kRgfxSelOpenContext: {
      if (!in.empty() || out.size() != 5) return kIOReturnBadArgument;
      std::lock_guard<std::mutex> hold(g_lock);
      if (g_slot >= 0) return kIOReturnExclusiveAccess;
      int slot = -1;
      {
        shm::Hold table(g_table->lock);
        for (uint32_t i = 0; i < kContexts && slot < 0; ++i) {
          int32_t pid = g_table->holder[i];
          if (pid == 0 || (kill(pid, 0) != 0 && errno == ESRCH)) slot = static_cast<int>(i);
        }
        if (slot >= 0) g_table->holder[slot] = getpid();
      }
      if (slot < 0) return kIOReturnNoResources;
      g_slot = slot;
      g_window = vm::allocate(g_record.region_size);
      if (!g_window) {
        give_back();
        return kIOReturnNoMemory;
      }
      const uint64_t number = static_cast<uint64_t>(slot) + 1;
      out[0] = number;
      out[1] = number << kRgfxContextObjIdShift;
      out[2] = kRgfxContextVaBase + static_cast<uint64_t>(slot) * kRgfxContextVaSpan;
      out[3] = g_window;
      out[4] = g_record.region_size;
      return 0;
    }
    case kRgfxSelWaitCompletions: {
      if (in.empty() || out.size() != 1) return kIOReturnBadArgument;
      uint32_t closes;
      {
        std::lock_guard<std::mutex> hold(g_lock);
        if (g_slot < 0) return kIOReturnNotOpen;
        closes = g_closes.load();
      }
      while (g_closes.load() == closes) shm::wait(&g_closes, closes, -1);
      return kIOReturnNotOpen;
    }
    default:
      return kIOReturnUnsupported;
  }
}

int32_t trap(uint32_t type, uint32_t index, const uint64_t*) {
  if (!g_present) return kIOReturnUnsupported;
  if ((type & 0xffff) == kIOGPUDeviceClient && index == kIOGPUTrapBackgroundAppRole) return 0;
  return kIOReturnUnsupported;
}

uint64_t event_port_open() {
  if (g_host.empty()) return 0;
  tell_gone_ports();
  uint64_t name = 0;
  return any_call(gpulink::kEventPort, {}, &name) == 0 ? name : 0;
}

int32_t event_method(uint64_t name, uint32_t selector, std::span<const uint64_t> in,
                     std::span<uint64_t> out) {
  constexpr uint32_t kExport = 10, kImport = 11;
  if (g_host.empty()) return kIOReturnUnsupported;
  const bool exporting = selector == kExport;
  if ((!exporting && selector != kImport) || in.size() != 3 || out.size() != (exporting ? 1u : 2u))
    return kIOReturnUnsupported;
  {
    std::lock_guard<std::mutex> hold(g_lock);
    if (g_opens == 0) return kIOReturnBadArgument;
  }
  tell_gone_ports();
  std::vector<uint8_t> none;
  const uint64_t args[] = {name, in[0], in[1], in[2]};
  return host_method(0, args, std::string(), 0, out, none,
                     exporting ? gpulink::kEventExport : gpulink::kEventImport);
}

void event_port_gone(uint64_t name) {
  if (!g_gone) return;
  shm::Hold hold(g_gone->lock);
  if (g_gone->count < sizeof g_gone->names / sizeof g_gone->names[0]) g_gone->names[g_gone->count++] = name;
}

namespace {
int g_display_fd = -1;
int g_display_pid = 0;

int32_t display_call(gpulink::Op op, std::initializer_list<uint64_t> in, uint64_t* out0 = nullptr) {
  if (g_host.empty()) return kIOReturnUnsupported;
  if (g_display_pid != getpid()) {
    if (g_display_fd >= 0) ::close(g_display_fd);
    g_display_fd = -1;
    g_display_pid = getpid();
  }
  if (g_display_fd < 0) g_display_fd = dial();
  if (g_display_fd < 0) return kIOReturnNotReady;
  const int32_t r = plain_call(g_display_fd, op, in, out0);
  if (r == kIOReturnNotReady) {
    ::close(g_display_fd);
    g_display_fd = -1;
  }
  return r;
}
}

bool event_wait(uint64_t name, uint64_t value, uint32_t timeout_ms) {
  return display_call(gpulink::kEventWait, {name, value, timeout_ms}) == 0;
}

void event_signal(uint64_t name, uint64_t value) { display_call(gpulink::kEventSignal, {name, value}); }

gpulink::SwapResult swap_surface(uint32_t surface, uint64_t since_ns, uint64_t period_ns,
                                 uint64_t wait_name, uint64_t wait_value, uint32_t timeout_ms,
                                 uint64_t signal_name, uint64_t signal_value, uint32_t swap,
                                 uint64_t not_before_ns) {
  static std::atomic<bool> g_plain_swaps{false};
  uint64_t out = 0;
  bool plain = g_plain_swaps.load(std::memory_order_relaxed);
  const int32_t result = gpulink::ask_swap(
      [&](bool whole) {
        out = 0;
        if (whole)
          return display_call(gpulink::kSwap, {surface, since_ns, period_ns, wait_name, wait_value, timeout_ms,
                                               signal_name, signal_value, swap, not_before_ns},
                              &out);
        return display_call(gpulink::kSwap, {surface, since_ns, period_ns, wait_name, wait_value, timeout_ms,
                                             signal_name, signal_value},
                            &out);
      },
      kIOReturnBadArgument, &plain);
  if (plain && !g_plain_swaps.exchange(true, std::memory_order_relaxed))
    logf("ikernel: the GPU's host takes a swap without its id and time: an older one, which tells no swap's time");
  if (result == kIOReturnUnsupported) return gpulink::SwapResult::Separate;
  return gpulink::swap_reply(result == 0, out);
}

bool frame_thread(bool compositor, bool launch) {
  if (g_host.empty()) return false;
  const int fd = dial();
  if (fd < 0) return false;
  const uint64_t kind = compositor ? 1ull : launch ? 2ull : 0ull;
  const int32_t r =
      plain_call(fd, gpulink::kFrameThread, {static_cast<uint64_t>(syscall(SYS_gettid)), kind});
  ::close(fd);
  return r == 0;
}

bool present_surface(uint32_t surface, bool* copied, uint64_t since_ns, uint64_t period_ns, uint32_t swap,
                     uint64_t not_before_ns) {
  uint64_t out = 0;
  const bool shown =
      display_call(gpulink::kPresent, {surface, since_ns, period_ns, swap, not_before_ns}, &out) == 0;
  if (copied) *copied = shown && out == 1;
  return shown;
}

int shown(int* link, Shown* out, int max, uint32_t timeout_ms, unsigned feedback) {
  if (g_host.empty()) return -1;
  if (*link < 0) *link = dial();
  if (*link < 0) return -1;
  gpulink::Request rq{};
  rq.magic = gpulink::kMagic;
  rq.op = gpulink::kShown;
  rq.in[rq.scalars_in++] = timeout_ms;
  if (feedback) rq.in[rq.scalars_in++] = feedback;
  gpulink::Reply rp{};
  std::vector<uint8_t> bytes;
  if (!exchange(*link, rq, nullptr, rp, bytes)) return -1;
  if (rp.result != 0) return -2;
  return gpulink::read_shown(rp, out, max);
}

bool surface_ram(int* fd, uint64_t* size, bool* polling) {
  if (g_host.empty()) return false;
  std::lock_guard<std::mutex> hold(g_ram_lock);
  if (g_ram_fd >= 0 && g_ram_fd < fileport::kPrivate && !owns_low_ram_fd()) {
    g_ram_fd = -1;
    g_ram_size = 0;
  }
  if (g_ram_fd == -1) {
    g_ram_fd = -2;
    const int link = dial();
    if (link >= 0) {
      gpulink::Request rq{};
      rq.magic = gpulink::kMagic;
      rq.op = gpulink::kSurfaceRam;
      gpulink::Reply rp{};
      std::vector<uint8_t> bytes;
      int file = -1;
      if (exchange(link, rq, nullptr, rp, bytes, &file) && rp.result == 0 && file >= 0 && rp.out[0] != 0) {
        int backing = prefer_private(file);
        if (backing < fileport::kPrivate) {
          struct stat st;
          if (fstat(backing, &st) < 0) {
            ::close(backing);
            ::close(link);
            g_ram_fd = -1;
            return false;
          }
          g_ram_dev = st.st_dev;
          g_ram_ino = st.st_ino;
        }
        g_ram_size = rp.out[0];
        g_ram_polling = rp.scalars_out >= 2 && (rp.out[1] & gpulink::kSurfacePolling);
        g_ram_fd = backing;
      } else if (file >= 0) {
        ::close(file);
      }
      ::close(link);
    }
  }
  if (g_ram_fd < 0) return false;
  *fd = g_ram_fd;
  *size = g_ram_size;
  if (polling) *polling = g_ram_polling;
  return true;
}

void surface_publish(uint32_t id) { any_call(gpulink::kSurfacePublish, {id}); }

void surface_lock(uint32_t id, bool read_only) { any_call(gpulink::kSurfaceLock, {id, read_only ? 1u : 0u}); }

bool surface_gone(uint32_t id) { return any_call(gpulink::kSurfaceGone, {id}) == 0; }

bool surface_client_gone(uint64_t client) {
  uint64_t echoed = 0;
  return client && any_call(gpulink::kSurfaceClientGone, {client}, &echoed) == 0 && echoed == client;
}

uint32_t released_surfaces(std::span<const uint32_t> ids) {
  if (g_host.empty() || ids.empty() || ids.size() > gpulink::kScalars) return 0;
  const int fd = take_plain();
  if (fd < 0) return 0;
  gpulink::Request rq{};
  rq.magic = gpulink::kMagic;
  rq.op = gpulink::kSurfacePoll;
  rq.scalars_in = static_cast<uint32_t>(ids.size());
  rq.scalars_out = 1;
  std::copy(ids.begin(), ids.end(), rq.in);
  gpulink::Reply rp{};
  std::vector<uint8_t> bytes;
  const bool ok = exchange(fd, rq, nullptr, rp, bytes);
  give_plain(fd, ok);
  if (!ok || rp.result || rp.scalars_out != 1 || rp.struct_out_size ||
      (rp.out[0] >> ids.size())) return 0;
  return static_cast<uint32_t>(rp.out[0]);
}

}
