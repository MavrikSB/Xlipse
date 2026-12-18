

#include <arpa/inet.h>
#include <dirent.h>
#include <fcntl.h>
#include <linux/futex.h>
#include <linux/magic.h>
#include <netinet/in.h>
#include <linux/tcp.h>
#include <signal.h>
#include <string>
#include <string_view>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <sys/xattr.h>
#include <termios.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <utility>
#include <vector>

#include "avc.h"
#include "bsd_aio.h"
#include "bsd_lock.h"
#include "bluetooth.h"
#include "bluetooth_nexus.h"
#include "bsd_fd.h"
#include "vt_bridge.h"
#include "commpage.h"
#include "cpu_topo.h"
#include "fileport.h"
#include "gpu.h"
#include "hostlink.h"
#include "identity.h"
#include "iokit.h"
#include "cpu_topo.h"
#include "torch.h"
#include "wifi.h"
#include "darwin.h"
#include "download.h"
#include "loader.h"
#include "log.h"
#include "memobj.h"
#include "path.h"
#include "shm.h"
#include "signals.h"
#include "threads.h"
#include "ipc.h"
#include "isa_compat.h"
#include "kevent.h"
#include "proc.h"
#include "trap.h"
#include "vm.h"
#include "gen/trap_names.inc"

namespace idroid { extern char g_exe_path[1024]; extern bool g_ble_bridge; }
namespace idroid::trap {

void ble_mac(const char*, uint8_t, const uint8_t*, const uint8_t*, uint8_t*);
Sys sysctl(Ctx& c, const uint64_t* a);
Sys sysctlbyname(Ctx& c, const uint64_t* a);
Sys proc_info(Ctx& c, const uint64_t* a);
Sys proc_info_extended_id(Ctx& c, const uint64_t* a);
bool net_call(int n, const uint64_t* a, Sys* out);
int net_lo_closing(int fd);
void net_lo_closed(int port);
bool local_dgram(int fd);
Sys net_dgram_write(int fd, iovec* iov, int count);
bool net_route_fd(int fd);
Sys net_route_write(int fd, uint64_t buf, size_t len);
bool net_ctl_fd(int fd);
Sys net_ctl_write(int fd, const void* buf, size_t len);
bool net_ioctl(int fd, uint32_t cmd, uint64_t arg, Sys* out);
bool fs_call(Ctx& c, int n, const uint64_t* a, Sys* out);
const char* mount_point(int32_t fsid);
bool misc_call(Ctx& c, int n, const uint64_t* a, Sys* out);
Sys csops(Ctx& c, const uint64_t* a);

namespace {

using namespace idroid::gen;
namespace d = idroid::darwin;

template <typename T>
T* gp(uint64_t addr) { return reinterpret_cast<T*>(addr); }
const char* gstr(uint64_t addr) { return reinterpret_cast<const char*>(addr); }

Sys host(long r) { return r < 0 ? Sys::fail(d::err(errno)) : Sys::ok(static_cast<uint64_t>(r)); }

void screen_tcp_sample(int fd, int64_t now_us) {
  static std::atomic<int64_t> next{};
  auto due = next.load(std::memory_order_relaxed);
  if (now_us < due || !next.compare_exchange_strong(due, now_us + 500000, std::memory_order_relaxed))
    return;
  const int saved = errno;
  tcp_info info{};
  socklen_t size = sizeof info;
  if (!getsockopt(fd, IPPROTO_TCP, TCP_INFO, &info, &size) &&
      size >= offsetof(tcp_info, tcpi_total_retrans) + sizeof info.tcpi_total_retrans) {
    const long long notsent = size >= offsetof(tcp_info, tcpi_notsent_bytes) + sizeof info.tcpi_notsent_bytes
                                ? static_cast<long long>(info.tcpi_notsent_bytes) : -1;
    int queued = -1, nodelay = -1;
    if (ioctl(fd, TIOCOUTQ, &queued)) queued = -1;
    size = sizeof nodelay;
    if (getsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, &size)) nodelay = -1;
    logf("screen tcp us %lld fd=%d outq=%d notsent=%lld rtt_us=%u total_retrans=%u nodelay=%d",
         static_cast<long long>(now_us), fd, queued, notsent, info.tcpi_rtt, info.tcpi_total_retrans, nodelay);
  }
  errno = saved;
}


bool fd_guest_path(int fd, char* out) {
  char proc[64], host[path::kMax];
  snprintf(proc, sizeof proc, "/proc/self/fd/%d", fd);
  ssize_t n = readlink(proc, host, sizeof host - 1);
  if (n <= 0) return false;
  host[n] = 0;
  return path::strip_root(host, out);
}

bool disk_node(const char* host_path, bool* raw, uint32_t* rdev, char* image) {
  if (strncmp(host_path, "/dev/", 5) != 0 || !iokit::disk_node(host_path + 5, raw, rdev)) return false;
  if (image) snprintf(image, path::kMax, "%s/../disks/%s", path::root(), host_path + 5 + (*raw ? 1 : 0));
  return true;
}

bool host_path_is_disk(const char* host, uint32_t* rdev = nullptr) {
  if (!host) return false;
  char dir[path::kMax];
  snprintf(dir, sizeof dir, "%s", path::root());
  char* slash = strrchr(dir, '/');
  if (!slash) return false;
  snprintf(slash, sizeof dir - (slash - dir), "/disks/");
  size_t dlen = strlen(dir);
  if (strncmp(host, dir, dlen) != 0) return false;
  bool raw;
  uint32_t dev = 0;
  iokit::disk_node(host + dlen, &raw, &dev);
  if (rdev) *rdev = dev;
  return true;
}

bool fd_is_disk(int fd, struct stat* st, uint32_t* rdev = nullptr) {
  char proc[64], host[path::kMax];
  snprintf(proc, sizeof proc, "/proc/self/fd/%d", fd);
  ssize_t n = readlink(proc, host, sizeof host - 1);
  if (n <= 0) return false;
  host[n] = 0;
  return host_path_is_disk(host, rdev) && fstat(fd, st) == 0;
}

void disk_stat(struct stat* st, bool raw, uint32_t rdev) {
  *st = {};
  st->st_mode = (raw ? S_IFCHR : S_IFBLK) | 0640;
  st->st_nlink = 1;
  st->st_gid = 5;
  st->st_ino = 0x300 + (rdev & 0xff) * 2 + raw;
  st->st_blksize = 4096;
}

int at_path(int64_t dirfd, uint64_t p, bool follow, char* host_out,
            struct stat* st_out = nullptr, bool* have_st = nullptr) {
  if (have_st) *have_st = false;
  const char* gpth = gstr(p);
  if (!gpth) return d::EFAULT_;
  char base[path::kMax];
  const char* b = nullptr;
  if (gpth[0] != '/' && static_cast<int32_t>(dirfd) != d::AT_FDCWD_) {
    if (!fd_guest_path(static_cast<int>(dirfd), base)) return d::EBADF_;
    b = base;
  }
  if (st_out && have_st) return path::resolve_stat(gpth, follow, host_out, st_out, have_st, b);
  return path::resolve(gpth, follow, host_out, nullptr, b);
}

Sys open_ble(int flags) {
  ILOG(kTrap, "ble: open by %s", g_exe_path);
  if (!g_ble_bridge) return Sys::fail(d::ENOENT_);
  if ((flags & O_ACCMODE) != O_RDWR ||
      (strcmp(g_exe_path, "/usr/sbin/bluetoothd") && strcmp(g_exe_path, "/usr/libexec/idroid-bled") &&
       strcmp(g_exe_path, "/usr/local/bin/ble-probe"))) return Sys::fail(d::EACCES_);
  if (flags & O_NONBLOCK) return Sys::fail(d::EINVAL_);
  return host(bluetooth::connect_radio());
}

}
}

int idroid::bluetooth::connect_radio() {
  using trap::ble_mac;
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = htons(37851);
  int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) return -1;
  auto fail = [fd](int e) {
    ILOG(kTrap, "ble: link error %d", e);
    close(fd);
    errno = e;
    return -1;
  };
  timeval timeout{2, 0};
  if (setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout) ||
      setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout) ||
      connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr)) return fail(errno);
  char file[path::kMax];
  if (snprintf(file, sizeof file, "%s/../ble.key", path::root()) >= static_cast<int>(sizeof file))
    return fail(ENAMETOOLONG);
  int keyfd = open(file, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (keyfd < 0) return fail(errno);
  struct stat st{};
  char prefix[65];
  bool valid = !fstat(keyfd, &st) && S_ISREG(st.st_mode) && st.st_uid == getuid() &&
               !(st.st_mode & 0077) && st.st_size == 64 && read(keyfd, prefix, 64) == 64;
  close(keyfd);
  if (!valid) return fail(EACCES);
  uint8_t hello[33] = {1}, reply[64], digest[32];
  if (getrandom(hello + 1, 32, 0) != 32 ||
      send(fd, hello, sizeof hello, MSG_NOSIGNAL) != sizeof hello ||
      recv(fd, reply, sizeof reply, MSG_WAITALL) != sizeof reply) return fail(EIO);
  ble_mac(prefix, 1, hello + 1, reply, digest);
  unsigned diff = 0;
  for (int i = 0; i < 32; i++) diff |= digest[i] ^ reply[32 + i];
  if (diff) return fail(EACCES);
  ble_mac(prefix, 2, hello + 1, reply, digest);
  if (send(fd, digest, sizeof digest, MSG_NOSIGNAL) != sizeof digest) return fail(EIO);
  timeout.tv_sec = 15;
  if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout)) return fail(errno);
  return fd;
}

namespace idroid::trap {
namespace {
bool folder_provider() {
  constexpr char suffix[] = "/Install.app/PlugIns/Folder.appex/Folder";
  if (!std::string_view(g_exe_path).ends_with(suffix)) return false;
  proc::ExecImage image;
  if (!proc::image_of(proc::self_pid(), nullptr, 0, &image) || image.fd < 0) return false;
  std::string path = std::string(path::root()) + "/../folder-provider/Folder";
  int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) return false;
  struct stat st;
  bool match = !fstat(fd, &st) && st.st_size > 0 && static_cast<uint64_t>(st.st_size) == image.size;
  char a[4096], b[4096];
  for (off_t pos = 0; match && pos < st.st_size; pos += sizeof a) {
    ssize_t n = std::min<off_t>(sizeof a, st.st_size - pos);
    match = pread(fd, a, n, pos) == n && pread(image.fd, b, n, pos) == n && !memcmp(a, b, n);
  }
  close(fd);
  return match;
}

Sys open_bridge(int flags, const char* name, uint8_t stream, unsigned decoder = 0) {
  sockaddr_un address{};
  address.sun_family = AF_UNIX;
  if (snprintf(address.sun_path, sizeof(address.sun_path), "%s/../%s", path::root(), name) >=
      static_cast<int>(sizeof(address.sun_path))) return Sys::fail(d::ENAMETOOLONG_);
  int fd = socket(AF_UNIX, SOCK_STREAM | ((flags & O_CLOEXEC) ? SOCK_CLOEXEC : 0), 0);
  if (fd < 0) return host(fd);
  if (connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
    const int err = errno;
    close(fd);
    return Sys::fail(d::err(err));
  }
  ucred peer{};
  socklen_t peer_len = sizeof(peer);
  if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &peer_len) != 0 || peer.uid != getuid()) {
    close(fd);
    return Sys::fail(d::EACCES_);
  }
  if (stream) {
    const ssize_t sent = send(fd, &stream, sizeof(stream), MSG_NOSIGNAL);
    if (sent != sizeof(stream)) {
      const int err = sent < 0 ? errno : EIO;
      close(fd);
      return Sys::fail(d::err(err));
    }
  } else if (decoder) {

    timeval timeout{4, 0};
    if (setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) ||
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout))) {
      const int err = errno;
      close(fd);
      return Sys::fail(d::err(err));
    }
    int rcvbuf = 4 * 1024 * 1024;
    int sndbuf = 512 * 1024;
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
    setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));
    uint8_t admitted;
    if (recv(fd, &admitted, 1, 0) != 1 || !avc::admitted(admitted, decoder)) {
      close(fd);
      return Sys::fail(d::EBUSY_);
    }
  }
  if ((flags & O_NONBLOCK) && fcntl(fd, F_SETFL, O_NONBLOCK) != 0) {
    const int err = errno;
    close(fd);
    return Sys::fail(d::err(err));
  }
  return host(fd);
}

Sys open_camera(int flags, uint8_t stream) {
  if (strcmp(g_exe_path, "/usr/libexec/cameracaptured") || (flags & O_ACCMODE) != O_RDWR)
    return Sys::fail(d::EACCES_);
  return open_bridge(flags, "camera.sock", stream);
}





Sys open_haptic(int flags) {
  if (strcmp(g_exe_path, "/usr/libexec/audiomxd") || (flags & O_ACCMODE) != O_WRONLY)
    return Sys::fail(d::EACCES_);
  sockaddr_un address{};
  address.sun_family = AF_UNIX;
  if (snprintf(address.sun_path, sizeof address.sun_path, "%s/../haptic.sock", path::root()) >=
      static_cast<int>(sizeof address.sun_path))
    return Sys::fail(d::ENAMETOOLONG_);
  int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | ((flags & O_CLOEXEC) ? SOCK_CLOEXEC : 0), 0);
  if (fd < 0) return host(fd);
  ucred peer{};
  socklen_t peer_len = sizeof peer;
  int err = 0;
  if (connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof address) != 0)
    err = errno;
  else if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &peer_len) != 0 || peer.uid != getuid())
    err = EACCES;
  if (err) {
    close(fd);
    return Sys::fail(d::err(err));
  }
  signal(SIGPIPE, SIG_IGN);
  return host(fd);
}



Sys open_microphone(int dflags, bool demand) {

  const int mode = demand ? d::O_RDWR_ : d::O_RDONLY_;
  if (!identity::phone() || strcmp(g_exe_path, "/usr/libexec/audiomxd") ||
      dflags != (mode | d::O_NONBLOCK_ | d::O_CLOEXEC_))
    return Sys::fail(d::EACCES_);
  char fifo[path::kMax];
  if (snprintf(fifo, sizeof fifo, "%s/../%s", path::root(), demand ? "mic-demand.fifo" : "mic-pcm.fifo") >=
      static_cast<int>(sizeof fifo))
    return Sys::fail(d::ENAMETOOLONG_);
  int fd = open(fifo, (demand ? O_RDWR : O_RDONLY) | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0) return host(fd);
  struct stat st;
  if (fstat(fd, &st) != 0 || !S_ISFIFO(st.st_mode) || st.st_uid != getuid() ||
      (st.st_mode & 07777) != 0600 || st.st_nlink != 1) {
    close(fd);
    return Sys::fail(d::EACCES_);
  }
  return host(fd);
}

Sys do_open(int64_t dirfd, uint64_t p, int dflags, int mode) {
  const char* gpth = gstr(p);
  if (!gpth) return Sys::fail(d::EFAULT_);
  char host_path[path::kMax];
  bool follow = !(dflags & (d::O_NOFOLLOW_ | d::O_SYMLINK_));
  if (int e = at_path(dirfd, p, follow, host_path)) return Sys::fail(e);
  int lflags = d::open_flags_to_linux(dflags, host_path);
  if (path::has_nofollow_prefix(gpth)) lflags |= O_NOFOLLOW;
  if (((lflags & O_ACCMODE) != O_RDONLY || (lflags & (O_CREAT | O_TRUNC | O_APPEND))) &&
      d::is_macos_sealed_host_path(host_path)) {
    return Sys::fail(d::EROFS_);
  }
  if ((lflags & O_TRUNC) && is_log_file(-1, host_path)) {
    logf("ikernel: pid %d (%s) opens the kernel log with O_TRUNC (%s): not truncated", proc::self_pid(),
         g_exe_path, host_path);
    lflags &= ~O_TRUNC;
  }
  uint32_t want = static_cast<uint32_t>(mode) & 07777;
  bool narrow = (lflags & O_CREAT) && (want & 0600) != 0600;
  bool creating = (lflags & O_CREAT) && access(host_path, F_OK) != 0;
  bool raw;
  uint32_t rdev;
  char image[path::kMax];
  if (disk_node(host_path, &raw, &rdev, image)) {
    int fd = open(image, (lflags & O_ACCMODE) | O_CLOEXEC);
    ILOG(kPath, "open %s (disk image %s) -> %d", host_path, image, fd);
    return fd < 0 && errno == ENOENT ? Sys::fail(d::ENXIO_) : host(fd);
  }
  if (!strcmp(host_path, "/dev/idroid-quick-actions")) {
    if (strcmp(g_exe_path, "/usr/libexec/idroid-installd") || (lflags & O_ACCMODE) != O_RDONLY)
      return Sys::fail(d::EACCES_);
    char fifo[path::kMax];
    if (snprintf(fifo, sizeof fifo, "%s/../quick-actions.fifo", path::root()) >= static_cast<int>(sizeof fifo))
      return Sys::fail(d::ENAMETOOLONG_);
    if (mkfifo(fifo, 0600) != 0 && errno != EEXIST) return Sys::fail(d::err(errno));
    struct stat st;
    if (lstat(fifo, &st) != 0 || !S_ISFIFO(st.st_mode) || st.st_uid != getuid() || (st.st_mode & 0077))
      return Sys::fail(d::EACCES_);
    return host(open(fifo, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | (lflags & O_NONBLOCK)));
  }
  if (!strcmp(host_path, "/dev/idroid-network-report")) {
    if (strcmp(g_exe_path, "/usr/libexec/idroid-installd") || (lflags & O_ACCMODE) != O_WRONLY)
      return Sys::fail(d::EACCES_);
    char file[path::kMax];
    if (snprintf(file, sizeof file, "%s/../network-check.report", path::root()) >= static_cast<int>(sizeof file))
      return Sys::fail(d::ENAMETOOLONG_);
    int fd = open(file, O_WRONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return host(fd);
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != getuid() || (st.st_mode & 0077) ||
        st.st_nlink != 1 || st.st_size != 0) {
      close(fd);
      return Sys::fail(d::EACCES_);
    }
    return host(fd);
  }
  if (!strcmp(host_path, "/dev/idroid-ble")) return open_ble(lflags);
  if ((!strcmp(host_path, "/dev/idroid-bt-in") || !strcmp(host_path, "/dev/idroid-bt-out")) && bluetooth::enabled()) {
    if (strcmp(g_exe_path, "/usr/sbin/bluetoothd")) return Sys::fail(d::EACCES_);
    return host(bluetooth::open_endpoint(host_path, lflags));
  }
  if (!strcmp(host_path, "/dev/idroid-orientation-lock")) {
    if (strcmp(g_exe_path, "/usr/libexec/idroid-installd") || (lflags & O_ACCMODE) != O_WRONLY)
      return Sys::fail(d::EACCES_);
    char file[path::kMax];
    if (snprintf(file, sizeof file, "%s/../orientation-lock", path::root()) >= static_cast<int>(sizeof file))
      return Sys::fail(d::ENAMETOOLONG_);
    int fd = open(file, O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return host(fd);
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != getuid() || (st.st_mode & 0077) ||
        st.st_nlink != 1) {
      close(fd);
      return Sys::fail(d::EACCES_);
    }
    if (ftruncate(fd, 0) != 0) {
      int err = errno;
      close(fd);
      return Sys::fail(d::err(err));
    }
    return host(fd);
  }
  if (avc::requested && (!strcmp(host_path, avc::kDevice) || !strcmp(host_path, avc::kHevcDevice))) {
    unsigned codec = !strcmp(host_path, avc::kDevice) ? avc::kAvc : avc::kHevc;
    if (!(avc::registered.load() & codec)) return Sys::fail(d::EACCES_);
    if (!avc::is_service(g_exe_path) || (lflags & O_ACCMODE) != O_RDWR)
      return Sys::fail(d::EACCES_);
    return open_bridge(lflags | O_CLOEXEC, "avc.sock", 0, codec);
  }
  if (!strcmp(host_path, "/dev/idroid-folder")) {
    if ((lflags & O_ACCMODE) != O_RDWR || !folder_provider()) return Sys::fail(d::EACCES_);
    return open_bridge(lflags, "folder.sock", 0);
  }
  if (!strcmp(host_path, "/dev/idroid-camera-stream")) return open_camera(lflags, 5);
  if (!strcmp(host_path, "/dev/idroid-camera-front-stream")) return open_camera(lflags, 7);
  if (!strcmp(host_path, "/dev/idroid-camera-ultrawide-stream")) return open_camera(lflags, 6);
  if (!strcmp(host_path, "/dev/idroid-haptic")) return open_haptic(lflags);
  if (!strcmp(host_path, "/dev/idroid-mic-pcm")) return open_microphone(dflags, false);
  if (!strcmp(host_path, "/dev/idroid-mic-demand")) return open_microphone(dflags, true);
  if (!strcmp(host_path, hostlink::kAudioDevice)) {
    static constexpr const char* kMacDriverHelper =
        "/System/Library/Frameworks/CoreAudio.framework/Versions/A/XPCServices/"
        "com.apple.audio.Core-Audio-Driver-Service.helper.xpc/Contents/MacOS/"
        "com.apple.audio.Core-Audio-Driver-Service.helper";
    bool allowed = identity::mac()
                       ? (!strcmp(g_exe_path, "/usr/sbin/coreaudiod") || !strcmp(g_exe_path, kMacDriverHelper))
                       : !strcmp(g_exe_path, "/usr/libexec/audiomxd");
    if (!allowed) return Sys::fail(d::EPERM_);
    return host(hostlink::audio_open(lflags & O_CLOEXEC));
  }
  if (!strcmp(host_path, hostlink::kVolumeDevice)) return host(hostlink::volume_open(lflags & O_CLOEXEC));
  if (!strcmp(host_path, "/dev/fsevents")) return host(open("/dev/null", O_RDONLY | (lflags & O_CLOEXEC)));
  if (!strcmp(host_path, torch::kDevice))
    return host(torch::open_device(lflags & O_ACCMODE, (lflags & O_CLOEXEC) != 0,
                                   (lflags & O_NONBLOCK) != 0));
  int fd = open(host_path, lflags, narrow ? (want | 0600) : want);
  if (fd >= 0 && download::writer(g_exe_path, host_path, lflags)) {
    if (int error = download::lock_writer(fd, host_path)) {
      close(fd);
      return Sys::fail(d::err(error));
    }
  }
  if (fd >= 0 && narrow) d::set_guest_mode(nullptr, fd, want);
  if (fd >= 0 && creating) d::set_owner(host_path, fd, proc::cred().euid, proc::cred().egid, true, true);
  ILOG(kPath, "open %s -> %d", host_path, fd);
  return host(fd);
}

int access_guest(const char* host_path, int mode, bool use_effective) {
  struct stat st;
  if (stat(host_path, &st) != 0) return d::err(errno);
  if (mode == F_OK) return 0;
  if (access(host_path, mode) != 0) {
    int e = d::err(errno);
    if (e != d::EACCES_) return e;
  }
  d::apply_guest_mode(st, host_path, -1, true);
  const proc::Cred& cr = proc::cred();
  const uint32_t uid = use_effective ? cr.euid : cr.ruid;
  const uint32_t gid = use_effective ? cr.egid : cr.rgid;
  if (uid == 0) {
    if ((mode & X_OK) && !S_ISDIR(st.st_mode) && !(st.st_mode & 0111)) return d::EACCES_;
    return 0;
  }
  const int shift = st.st_uid == uid ? 6 : st.st_gid == gid ? 3 : 0;
  const uint32_t bits = (static_cast<uint32_t>(st.st_mode) >> shift) & 7;
  if ((mode & R_OK) && !(bits & 4)) return d::EACCES_;
  if ((mode & W_OK) && !(bits & 2)) return d::EACCES_;
  if ((mode & X_OK) && !(bits & 1)) return d::EACCES_;
  return 0;
}

Sys do_stat(const char* host_path, bool follow, uint64_t out, const struct stat* pre_st = nullptr) {
  struct stat st;
  int r;
  if (pre_st) {
    st = *pre_st;
    r = 0;
  } else {
    r = follow ? stat(host_path, &st) : lstat(host_path, &st);
  }
  bool raw;
  uint32_t rdev;
  if (r != 0 && errno == ENOENT && disk_node(host_path, &raw, &rdev, nullptr)) {
    disk_stat(&st, raw, rdev);
    d::stat_from_linux(st, gp<d::stat64_>(out));
    gp<d::stat64_>(out)->rdev = static_cast<int32_t>(rdev);
    return Sys::ok();
  }
  if (r != 0 && errno == ENOENT && !strcmp(host_path, torch::kDevice)) {
    memset(&st, 0, sizeof st);
    st.st_mode = S_IFCHR | 0666;
    st.st_nlink = 1;
    st.st_ino = 0x3fe;
    st.st_rdev = 0x0f01;
    st.st_blksize = 4096;
    d::stat_from_linux(st, gp<d::stat64_>(out));
    return Sys::ok();
  }
  if (r != 0) return Sys::fail(d::err(errno));
  d::apply_guest_mode(st, host_path, -1, follow);
  d::stat_from_linux(st, gp<d::stat64_>(out));
  gp<d::stat64_>(out)->flags = d::get_guest_flags(host_path, -1, follow);
  if (int32_t dev = volume_dev(host_path); dev >= 0) gp<d::stat64_>(out)->dev = dev;
  return Sys::ok();
}

int linux_prot(uint64_t p) { return static_cast<int>(p & 7); }

Sys do_mmap(const uint64_t* a) {
  uint64_t addr = a[0], len = vm::round_up(a[1]);
  int prot = linux_prot(a[2]);
  int flags = static_cast<int>(a[3]);
  int fd = static_cast<int>(a[4]);
  int64_t off = static_cast<int64_t>(a[5]);
  if (len == 0) return Sys::fail(d::EINVAL_);
  bool anon = flags & d::MAP_ANON_;
  if (flags & d::MAP_FIXED_) {
    if ((addr & (vm::kPage - 1)) || !vm::range_in_guest(addr, len)) return Sys::fail(d::EINVAL_);
    vm::note_ro_cache_write(addr, len);
  } else if (!(addr && !(addr & (vm::kPage - 1)) && vm::is_free(addr, len))) {
    bool heap = anon && vm::is_heap_tag(static_cast<uint32_t>(fd) >> 24);
    addr = vm::allocate(len, heap ? vm::kHeapRangeLo : (addr ? addr : vm::kAllocHint));
    if (!addr) return Sys::fail(d::ENOMEM_);
  }
  bool shared = (flags & d::MAP_SHARED_) || (anon && (flags & d::MAP_JIT_));
  int lflags = MAP_FIXED | (shared ? MAP_SHARED : MAP_PRIVATE);
  if (anon) lflags |= MAP_ANONYMOUS;
  if ((flags & d::MAP_NORESERVE_) || (anon && !shared && len >= (256ull << 20))) lflags |= MAP_NORESERVE;
  memobj::on_unmap(addr, len);
  const bool code = !anon && !(flags & d::MAP_SHARED_) && (prot & PROT_EXEC);
  void* r = mmap(reinterpret_cast<void*>(addr), len, code ? prot | PROT_WRITE : prot, lflags,
                 anon ? -1 : fd, anon ? 0 : off);
  if (r == MAP_FAILED) {
    int e = errno;
    if (!(flags & d::MAP_FIXED_)) vm::release(addr, len);
    return Sys::fail(d::err(e));
  }
  if (code) {
    struct stat st;
    if (fstat(fd, &st) == 0 && st.st_size > off) {
      uint64_t in_file = static_cast<uint64_t>(st.st_size - off);
      const uint64_t bytes = (in_file < len ? in_file : len) & ~3ull;
      loader::rewrite_tpidrro(addr, bytes);
      if (prot == (PROT_READ | PROT_EXEC)) isa_compat::note_image(addr, bytes);
    }
    mprotect(r, len, prot);
  }
  vm::mark(addr, len, true);
  memobj::bump_maps_gen();
  ILOG(kVm, "mmap %#llx+%#llx prot %d flags %#x fd %d off %#llx", (unsigned long long)addr,
       (unsigned long long)len, prot, flags, fd, (unsigned long long)off);
  return Sys::ok(addr);
}

int rlimit_resource(uint64_t r) {
  switch (r & 0xFFF) {
    case 0: return RLIMIT_CPU;
    case 1: return RLIMIT_FSIZE;
    case 2: return RLIMIT_DATA;
    case 3: return RLIMIT_STACK;
    case 4: return RLIMIT_CORE;
    case 5: return RLIMIT_AS;
    case 6: return RLIMIT_MEMLOCK;
    case 7: return RLIMIT_NPROC;
    case 8: return RLIMIT_NOFILE;
    default: return -1;
  }
}

int fcntl_flags_from_linux(int l) {
  int r = l & 3;
  if (l & O_NONBLOCK) r |= d::O_NONBLOCK_;
  if (l & O_APPEND) r |= d::O_APPEND_;
  return r;
}

Sys duplicated(int from, int to, bool clofork = false) {
  if (to >= 0) {
    kevent::fd_duplicated(from, to);
    necp_duplicated(from, to, clofork);
  }
  return host(to);
}



shm::Lock* g_status_lock;




bool anonymous_pipe(int fd) {
  struct statfs fs;
  return fstatfs(fd, &fs) == 0 && fs.f_type == PIPEFS_MAGIC;
}



template <typename Write, typename ShortWrite>
ssize_t pipe_write(int fd, Write op, ShortWrite short_write) {
  int flags = fcntl(fd, F_GETFL);
  if (flags < 0 || !(flags & O_NOATIME) || !anonymous_pipe(fd)) return op();
  sigset_t set, old, pending;
  sigemptyset(&set);
  sigaddset(&set, SIGPIPE);
  int error = pthread_sigmask(SIG_BLOCK, &set, &old);
  if (error) {
    errno = error;
    return -1;
  }
  bool had = sigpending(&pending) != 0 || sigismember(&pending, SIGPIPE);
  ssize_t result = op();
  int saved = errno;



  if (!had && ((result < 0 && saved == EPIPE) ||
               (result > 0 && !sigpending(&pending) && sigismember(&pending, SIGPIPE) &&
                short_write(static_cast<size_t>(result))))) {
    timespec zero{};
    while (sigtimedwait(&set, nullptr, &zero) < 0 && errno == EINTR) {}
  }
  pthread_sigmask(SIG_SETMASK, &old, nullptr);
  errno = saved;
  return result;
}

Sys do_fcntl(const uint64_t* a) {
  int fd = static_cast<int>(a[0]);
  int cmd = static_cast<int>(a[1]);
  uint64_t arg = a[2];
  switch (cmd) {
    case 73:
    case 74: {
      shm::Hold hold(*g_status_lock);
      int flags = fcntl(fd, F_GETFL);
      if (flags < 0) return host(flags);
      if (!anonymous_pipe(fd)) return Sys::fail(d::EINVAL_);
      if (cmd == 74) return Sys::ok((flags & O_NOATIME) != 0);
      return host(fcntl(fd, F_SETFL, arg ? flags | O_NOATIME : flags & ~O_NOATIME));
    }
    case 0: return duplicated(fd, fcntl(fd, F_DUPFD, static_cast<int>(arg)));
    case 67: return duplicated(fd, fcntl(fd, F_DUPFD_CLOEXEC, static_cast<int>(arg)));
    case 1: {
      int flags = fcntl(fd, F_GETFD);
      return flags < 0 ? host(flags) : Sys::ok(flags | necp_clofork(fd));
    }
    case 2: {
      int r = fcntl(fd, F_SETFD, static_cast<int>(arg));
      if (!r) necp_clofork(fd, static_cast<int>(arg & 2));
      return host(r);
    }
    case 3: {
      int r = fcntl(fd, F_GETFL);
      return r < 0 ? host(r) : Sys::ok(fcntl_flags_from_linux(r));
    }
    case 4: {
      shm::Hold hold(*g_status_lock);
      int cur = fcntl(fd, F_GETFL);
      if (cur < 0) return host(cur);
      int next = d::open_flags_to_linux(static_cast<int>(arg)) & (O_NONBLOCK | O_APPEND);
      next |= cur & O_NOATIME;

      if (cur & O_DIRECT) {
        struct stat st;
        if (fstat(fd, &st) == 0 && S_ISFIFO(st.st_mode)) next |= O_DIRECT;
      }
      return host(fcntl(fd, F_SETFL, next));
    }
    case 50:
    case 102: {
      char guest[path::kMax];
      if (!fd_guest_path(fd, guest)) return Sys::fail(d::EBADF_);



      constexpr char marker[] = " (deleted)";
      constexpr size_t suffix = sizeof(marker) - 1;
      size_t len = strlen(guest);
      auto marked = [&] { return len >= suffix && !strcmp(guest + len - suffix, marker); };
      if (marked()) {
        struct stat st;
        if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_nlink == 0) {


          if (!fd_guest_path(fd, guest)) return Sys::fail(d::EBADF_);
          len = strlen(guest);
          if (marked()) len -= suffix;
        }
      }
      if (len > 1023) len = 1023;
      memcpy(gp<char>(arg), guest, len);
      gp<char>(arg)[len] = '\0';
      return Sys::ok();
    }
    case 48:
    case 44:
    case 45:
    case 51:
    case 85:
    case 101:
      return Sys::ok();
    case 59:
    case 61:
    case 97:
    case 98:
    case 83:
    case 104:
      if (cmd == 97 && arg) {
        struct stat st;
        if (fstat(fd, &st) == 0) memcpy(gp<uint8_t>(arg), &st.st_size, 8);
      }
      return Sys::ok();
    case 7: case 8: case 9:
    case 10: case 93:
    case 90: case 91: case 92:
      return do_fcntl_lock(fd, cmd, arg);
    case 95:
      return Sys::ok();
    case 96:
      return Sys::ok(0);
    case 63:
      return Sys::ok(4);
    case 64:
      return Sys::ok();
    case 53:
    case 54:
      return Sys::ok();
    default:
      ILOG(kMissing, "fcntl cmd %d", cmd);
      return Sys::fail(d::EINVAL_);
  }
}

struct DarwinTermios {
  uint64_t iflag;
  uint64_t oflag;
  uint64_t cflag;
  uint64_t lflag;
  uint8_t cc[20];
  uint8_t pad[4];
  uint64_t ispeed;
  uint64_t ospeed;
};
static_assert(sizeof(DarwinTermios) == 72);

struct FlagMap { uint64_t darwin; tcflag_t linux_f; };
constexpr FlagMap kTermIflags[] = {
  {0x00000001u, IGNBRK},  {0x00000002u, BRKINT},  {0x00000004u, IGNPAR},
  {0x00000008u, PARMRK},  {0x00000010u, INPCK},   {0x00000020u, ISTRIP},
  {0x00000040u, INLCR},   {0x00000080u, IGNCR},   {0x00000100u, ICRNL},
  {0x00000200u, IXON},    {0x00000400u, IXOFF},   {0x00000800u, IXANY},
  {0x00002000u, IMAXBEL}, {0x00004000u, IUTF8},
};
constexpr FlagMap kTermOflags[] = {
  {0x00000001u, OPOST},  {0x00000002u, ONLCR},  {0x00000004u, XTABS},
  {0x00000020u, ONOCR},  {0x00000040u, ONLRET},
};
constexpr FlagMap kTermCflags[] = {
  {0x00000400u, CSTOPB}, {0x00000800u, CREAD},  {0x00001000u, PARENB},
  {0x00002000u, PARODD}, {0x00004000u, HUPCL},  {0x00008000u, CLOCAL},
  {0x00030000u, CRTSCTS},
};
constexpr FlagMap kTermLflags[] = {
  {0x00000001u, ECHOKE}, {0x00000002u, ECHOE},  {0x00000004u, ECHOK},
  {0x00000008u, ECHO},   {0x00000010u, ECHONL}, {0x00000020u, ECHOPRT},
  {0x00000040u, ECHOCTL},{0x00000080u, ISIG},   {0x00000100u, ICANON},
  {0x00000400u, IEXTEN}, {0x00000800u, EXTPROC},{0x00400000u, TOSTOP},
  {0x00800000u, FLUSHO}, {0x20000000u, PENDIN}, {0x80000000u, NOFLSH},
};
struct CcMap { uint8_t darwin_idx; uint8_t linux_idx; bool raw; };
constexpr CcMap kTermCc[] = {
  {0, VEOF, false},     {1, VEOL, false},     {2, VEOL2, false},
  {3, VERASE, false},   {4, VWERASE, false},  {5, VKILL, false},
  {6, VREPRINT, false}, {8, VINTR, false},    {9, VQUIT, false},
  {10, VSUSP, false},   {12, VSTART, false},  {13, VSTOP, false},
  {14, VLNEXT, false},  {15, VDISCARD, false},{16, VMIN, true},
  {17, VTIME, true},
};
struct BaudMap { speed_t linux_b; uint64_t rate; };
constexpr BaudMap kTermBauds[] = {
  {B0, 0}, {B50, 50}, {B75, 75}, {B110, 110}, {B134, 134}, {B150, 150}, {B200, 200},
  {B300, 300}, {B600, 600}, {B1200, 1200}, {B1800, 1800}, {B2400, 2400}, {B4800, 4800},
  {B9600, 9600}, {B19200, 19200}, {B38400, 38400}, {B57600, 57600}, {B115200, 115200},
  {B230400, 230400},
};

uint64_t baud_to_darwin(speed_t b) {
  for (const auto& m : kTermBauds) if (m.linux_b == b) return m.rate;
  return 38400;
}

speed_t baud_to_linux(uint64_t rate) {
  for (const auto& m : kTermBauds) if (m.rate == rate) return m.linux_b;
  return B38400;
}

void termios_to_darwin(const struct termios& lt, DarwinTermios* dt) {
  *dt = {};
  for (const auto& m : kTermIflags) if (lt.c_iflag & m.linux_f) dt->iflag |= m.darwin;
  for (const auto& m : kTermOflags) if ((lt.c_oflag & m.linux_f) == m.linux_f) dt->oflag |= m.darwin;
  switch (lt.c_cflag & CSIZE) {
    case CS5: dt->cflag |= 0x000u; break;
    case CS6: dt->cflag |= 0x100u; break;
    case CS7: dt->cflag |= 0x200u; break;
    default:  dt->cflag |= 0x300u; break;
  }
  for (const auto& m : kTermCflags) if (lt.c_cflag & m.linux_f) dt->cflag |= m.darwin;
  for (const auto& m : kTermLflags) if (lt.c_lflag & m.linux_f) dt->lflag |= m.darwin;
  memset(dt->cc, 0xff, sizeof dt->cc);
  for (const auto& m : kTermCc) {
    uint8_t v = lt.c_cc[m.linux_idx];
    dt->cc[m.darwin_idx] = (!m.raw && v == 0) ? 0xffu : v;
  }
  dt->ispeed = baud_to_darwin(cfgetispeed(&lt));
  dt->ospeed = baud_to_darwin(cfgetospeed(&lt));
}

void termios_to_linux(const DarwinTermios& dt, struct termios* lt) {
  tcflag_t imask = 0, omask = 0, cmask = CSIZE, lmask = 0;
  for (const auto& m : kTermIflags) imask |= m.linux_f;
  for (const auto& m : kTermOflags) omask |= m.linux_f;
  for (const auto& m : kTermCflags) cmask |= m.linux_f;
  for (const auto& m : kTermLflags) lmask |= m.linux_f;
  lt->c_iflag &= ~imask;
  lt->c_oflag &= ~omask;
  lt->c_cflag &= ~cmask;
  lt->c_lflag &= ~lmask;
  for (const auto& m : kTermIflags) if (dt.iflag & m.darwin) lt->c_iflag |= m.linux_f;
  for (const auto& m : kTermOflags) if (dt.oflag & m.darwin) lt->c_oflag |= m.linux_f;
  switch (dt.cflag & 0x300u) {
    case 0x000u: lt->c_cflag |= CS5; break;
    case 0x100u: lt->c_cflag |= CS6; break;
    case 0x200u: lt->c_cflag |= CS7; break;
    default:     lt->c_cflag |= CS8; break;
  }
  for (const auto& m : kTermCflags) if (dt.cflag & m.darwin) lt->c_cflag |= m.linux_f;
  for (const auto& m : kTermLflags) if (dt.lflag & m.darwin) lt->c_lflag |= m.linux_f;
  for (const auto& m : kTermCc) {
    uint8_t v = dt.cc[m.darwin_idx];
    lt->c_cc[m.linux_idx] = (!m.raw && v == 0xffu) ? 0u : v;
  }
  cfsetispeed(lt, baud_to_linux(dt.ispeed));
  cfsetospeed(lt, baud_to_linux(dt.ospeed));
}

Sys do_ioctl_termios(int fd, uint32_t req, uint64_t arg) {
  if (!arg || !vm::range_in_guest(arg, sizeof(DarwinTermios))) return Sys::fail(d::EFAULT_);
  struct termios lt{};
  if (tcgetattr(fd, &lt) != 0) return Sys::fail(d::err(errno));
  if (req == 0x40487413u) {
    DarwinTermios dt;
    termios_to_darwin(lt, &dt);
    memcpy(gp<void>(arg), &dt, sizeof dt);
    return Sys::ok();
  }
  DarwinTermios dt;
  memcpy(&dt, gp<const void>(arg), sizeof dt);
  termios_to_linux(dt, &lt);
  int act = req == 0x80487415u ? TCSADRAIN : req == 0x80487416u ? TCSAFLUSH : TCSANOW;
  return tcsetattr(fd, act, &lt) == 0 ? Sys::ok() : Sys::fail(d::err(errno));
}

Sys do_getdirentries64(const uint64_t* a) {
  int64_t base = 0;
  int e = 0;
  int64_t n = bsd_fd::getdirentries64(static_cast<int>(a[0]), gp<uint8_t>(a[1]), a[2],
                                     a[3] ? &base : nullptr, &e);
  if (n < 0) return Sys::fail(e);
  if (a[3]) memcpy(gp<uint8_t>(a[3]), &base, 8);
  char dir[path::kMax];
  if (n > 0 && fd_guest_path(static_cast<int>(a[0]), dir)) {
    const uint8_t* block = gp<const uint8_t>(a[1]);
    const int32_t fsid = volume_dev(static_cast<int>(a[0]));
    size_t at = 0;
    bsd_fd::Listed e;
    while (bsd_fd::listed_at(block, static_cast<size_t>(n), &at, &e)) {
      if (!e.namlen || bsd_fd::listed_is_dot(e)) continue;
      char g[path::kMax];
      int k = snprintf(g, sizeof g, "%s/%.*s", strcmp(dir, "/") ? dir : "", static_cast<int>(e.namlen),
                       e.name);
      if (k > 0 && k < static_cast<int>(sizeof g)) note_inode_path(fsid, e.ino, g);
    }
  }
  return Sys::ok(static_cast<uint64_t>(n));
}

bool ulock_shared(uint32_t type) { return type == 3 || type == 4 || type == 6; }
bool ulock_64(uint32_t type) { return type == 4 || type == 5 || type == 6; }

Sys ulock_result(uint32_t op, int err, uint64_t value = 0) {
  if (!err) return Sys::ok(value);
  if (op & 0x01000000u) return Sys::ok(static_cast<uint64_t>(-static_cast<int64_t>(err)));
  return Sys::fail(err);
}

uint32_t* cv_useq(uint64_t cv) {
  uint32_t bits;
  memcpy(&bits, reinterpret_cast<void*>(cv + 12), 4);
  bool misalign = (bits >> 29) & 1;
  return reinterpret_cast<uint32_t*>(cv + (misalign ? 24 : 32));
}

Sys psynch_mutexdrop(uint64_t m);

Sys psynch_cvwait(const uint64_t* a) {
  uint32_t* u = cv_useq(a[0]);
  uint32_t seen = static_cast<uint32_t>(a[2]);
  int64_t sec = static_cast<int64_t>(a[6]);
  int32_t nsec = static_cast<int32_t>(a[7]);
  struct timespec ts{static_cast<time_t>(sec), nsec}, *tp = (sec || nsec) ? &ts : nullptr;
  if (a[3]) psynch_mutexdrop(a[3]);
  long r = syscall(SYS_futex, u, FUTEX_WAIT, seen, tp, nullptr, 0);
  if (r != 0 && errno == ETIMEDOUT) return Sys::fail(d::ETIMEDOUT_);
  return Sys::fail(d::EINTR_);
}

Sys psynch_cvwake(uint64_t cv, bool all) {
  syscall(SYS_futex, cv_useq(cv), FUTEX_WAKE, all ? INT32_MAX : 1, nullptr, nullptr, 0);
  return Sys::ok(0);
}

Sys psynch_cvsignal(const uint64_t* a) {
  if (!a[3]) return psynch_cvwake(a[0], false);

  if (!vm::range_in_guest(a[0], 48)) return Sys::fail(d::EFAULT_);
  uint32_t bits = 0;
  iovec local{&bits, sizeof bits}, remote{reinterpret_cast<void*>(a[0] + 12), sizeof bits};
  if (process_vm_readv(getpid(), &local, 1, &remote, 1, 0) != sizeof bits) return Sys::fail(d::EFAULT_);
  uint64_t u_addr = a[0] + (((bits >> 29) & 1) ? 24 : 32);
  if ((u_addr & 3) || !vm::range_in_guest(u_addr, 4)) return Sys::fail(d::EFAULT_);
  uint32_t* u = reinterpret_cast<uint32_t*>(u_addr);

  uint32_t seen = static_cast<uint32_t>(a[2]);
  uint32_t limit = static_cast<uint32_t>(a[1]) & ~0xffu;
  for (int faults = 0; static_cast<int32_t>(limit - seen) > 0;) {
    int r = idroid_guest_cas32(u, &seen, limit);
    if (r > 0) break;
    if (r < 0) {
      if (++faults >= 3) return Sys::fail(d::EFAULT_);
      sched_yield();
    }
  }
  syscall(SYS_futex, u, FUTEX_WAKE, INT32_MAX, nullptr, nullptr, 0);
  return Sys::ok(0);
}

struct MutexGrant {
  std::atomic<uint64_t> addr{0};
  std::atomic<uint32_t> grants{0};
};
constexpr int kMutexSlots = 4096;
MutexGrant g_mutex_grants[kMutexSlots];

MutexGrant* mutex_slot(uint64_t m) {
  uint32_t h = static_cast<uint32_t>((m >> 3) * 2654435761u) % kMutexSlots;
  for (int i = 0; i < kMutexSlots; ++i) {
    MutexGrant& g = g_mutex_grants[(h + i) % kMutexSlots];
    uint64_t cur = g.addr.load();
    if (cur == m) return &g;
    if (cur == 0) {
      uint64_t zero = 0;
      if (g.addr.compare_exchange_strong(zero, m) || zero == m) return &g;
    }
  }
  return nullptr;
}

constexpr uint32_t kRwInc = 0x100, kRwCount = ~0xffu;
constexpr uint32_t kRwlK = 0x01, kRwlE = 0x02, kRwlW = 0x04, kRwlM = 0x40, kRwlI = 0x80;
constexpr uint32_t kRwsS = 0x01, kRwsSave = 0x04;

bool rw_lower(uint32_t x, uint32_t y) {
  x &= kRwCount, y &= kRwCount;
  return x < y ? (y - x) < (kRwCount / 2) : (x - y) > (kRwCount / 2);
}
bool rw_higher(uint32_t x, uint32_t y) {
  x &= kRwCount, y &= kRwCount;
  return x > y ? (x - y) < (kRwCount / 2) : (y - x) > (kRwCount / 2);
}
bool rw_same(uint32_t x, uint32_t y) { return (x & kRwCount) == (y & kRwCount); }

uint32_t rw_diff(uint32_t upto, uint32_t lowest) {
  upto &= kRwCount, lowest &= kRwCount;
  if (upto == lowest) return 0;
  if (rw_lower(upto, lowest)) std::swap(upto, lowest);
  uint32_t d = upto > lowest ? upto - lowest : (kRwCount - lowest) + upto + kRwInc;
  return d >> 8;
}

struct RwWaiter {
  RwWaiter* next = nullptr;
  uint32_t seq = 0;
  uint32_t bits = 0;
  std::atomic<uint32_t> granted{0};
};

struct RwQueue {
  uint64_t addr = 0;
  RwWaiter* first[2] = {nullptr, nullptr};
  uint32_t count[2] = {0, 0};
  bool init_cleared = false;
  bool overlap_guard = false;
  uint32_t next_seq = kRwsS, last_seq = kRwsS, last_unlock_seq = kRwlI;
  uint32_t prepost_count = 0, prepost_lseq = 0, prepost_sseq = kRwsS;
  int64_t used_at = 0;

  bool in_use() const { return count[0] || count[1] || prepost_count; }
  void clear() {
    next_seq = kRwsS, overlap_guard = false;
    prepost_count = 0, prepost_lseq = 0, prepost_sseq = kRwsS;
    last_unlock_seq = kRwlI, last_seq = kRwsS;
  }
};
constexpr int kRwQueues = 512;
constexpr int64_t kRwIdleSeconds = 10;
RwQueue g_rw_queues[kRwQueues];
std::atomic<int> g_rw_lock{0};

void rw_table_lock() {
  while (g_rw_lock.exchange(1, std::memory_order_acquire)) sched_yield();
}
void rw_table_unlock() { g_rw_lock.store(0, std::memory_order_release); }

RwQueue* rw_queue(uint64_t addr) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  RwQueue* spare = nullptr;
  for (auto& q : g_rw_queues) {
    if (q.addr == addr) {
      if (!q.in_use() && now.tv_sec - q.used_at >= kRwIdleSeconds) {
        q.clear();
        q.init_cleared = false;
      }
      q.used_at = now.tv_sec;
      return &q;
    }
    if (q.in_use()) continue;
    if (!spare || (spare->addr && (!q.addr || q.used_at < spare->used_at))) spare = &q;
  }
  if (!spare) return nullptr;
  spare->clear();
  spare->init_cleared = false;
  spare->addr = addr;
  spare->used_at = now.tv_sec;
  return spare;
}

void rw_enqueue(RwQueue& q, int kind, RwWaiter* w) {
  RwWaiter** at = &q.first[kind];
  while (*at && !rw_higher((*at)->seq, w->seq)) at = &(*at)->next;
  w->next = *at;
  *at = w;
  ++q.count[kind];
}

void rw_wake_first(RwQueue& q, int kind, uint32_t bits) {
  RwWaiter* w = q.first[kind];
  q.first[kind] = w->next;
  --q.count[kind];
  w->bits = bits;
  w->granted.store(1, std::memory_order_release);
  syscall(SYS_futex, &w->granted, FUTEX_WAKE_PRIVATE, 1, nullptr, nullptr, 0);
}

uint32_t rw_count_to(const RwQueue& q, int kind, uint32_t upto) {
  if (!q.count[kind] || rw_higher(q.first[kind]->seq, upto)) return 0;
  uint32_t n = 0;
  for (RwWaiter* w = q.first[kind]; w; w = w->next) {
    if (rw_higher(w->seq, upto)) break;
    ++n;
    if (rw_same(w->seq, upto)) break;
  }
  return n;
}

bool rw_check_init(RwQueue& q, uint32_t lgen) {
  if (!(lgen & kRwlI)) return false;
  if (!q.init_cleared) {
    q.clear();
    q.init_cleared = true;
  }
  return true;
}

uint32_t rw_grant(RwQueue& q, uint32_t rw_wc, int self, uint32_t self_seq, bool* self_granted) {
  q.last_seq = rw_wc;
  q.last_unlock_seq = rw_wc & kRwCount;
  q.overlap_guard = false;
  if (self_granted) *self_granted = false;

  bool present[2];
  uint32_t low[2] = {0, 0};
  for (int k = 0; k < 2; ++k) {
    present[k] = q.count[k] || self == k;
    if (!present[k]) continue;
    low[k] = q.count[k] ? q.first[k]->seq : self_seq;
    if (q.count[k] && self == k && rw_lower(self_seq, low[k])) low[k] = self_seq;
  }
  if (!present[0] && !present[1]) return 0;

  uint32_t bits = 0;
  if (present[0] && !(present[1] && rw_lower(low[1], low[0]))) {
    uint32_t n;
    bool mine = false;
    if (present[1]) {
      bits |= kRwlW | kRwlK;
      n = rw_count_to(q, 0, low[1]);
      mine = self == 0 && rw_lower(self_seq, low[1]);
    } else {
      q.overlap_guard = true;
      n = q.count[0];
      mine = self == 0;
    }
    if (mine) ++n;
    bits += n << 8;
    q.next_seq = (rw_wc & kRwCount) + bits;
    if (mine && self_granted) *self_granted = true;
    while (q.count[0] && (!present[1] || rw_lower(q.first[0]->seq, low[1]))) rw_wake_first(q, 0, bits);
  } else {
    bits = kRwInc | kRwlK | kRwlE;
    if (self == 1 && low[1] == (self_seq & kRwCount)) {
      if (q.count[1]) bits |= kRwlW;
      if (self_granted) *self_granted = true;
    } else {
      if (q.count[1] > 1 || self == 1) bits |= kRwlW;
      rw_wake_first(q, 1, bits);
    }
    q.next_seq = (rw_wc & kRwCount) + bits;
  }
  return bits;
}

Sys psynch_rw_lock(int kind, const uint64_t* a) {
  uint32_t lgen = static_cast<uint32_t>(a[1]), rw_wc = static_cast<uint32_t>(a[3]);
  uint32_t seq = lgen & kRwCount;
  RwWaiter self;
  self.seq = seq;

  rw_table_lock();
  RwQueue* q = rw_queue(a[0]);
  if (!q) {
    rw_table_unlock();
    logf("psynch rwlock %#llx: every queue is in use", static_cast<unsigned long long>(a[0]));
    return Sys::fail(d::ENOMEM_);
  }
  rw_check_init(*q, lgen);

  if (kind == 0 && q->overlap_guard && !(rw_wc & kRwsSave) && !(lgen & kRwlW) &&
      (rw_lower(rw_wc, q->next_seq) || rw_same(rw_wc, q->next_seq) ||
       rw_higher(q->last_seq, rw_wc) || rw_same(q->last_seq, rw_wc))) {
    q->next_seq += kRwInc;
    uint32_t bits = kRwInc | (q->next_seq & 0xff) | kRwlM;
    rw_table_unlock();
    return Sys::ok(bits);
  }

  if (q->prepost_count && (rw_lower(seq, q->prepost_lseq) || rw_same(seq, q->prepost_lseq))) {
    if (--q->prepost_count == 0) {
      uint32_t sseq = q->prepost_sseq;
      q->prepost_lseq = 0, q->prepost_sseq = kRwsS;
      q->init_cleared = false;
      bool mine = false;
      uint32_t bits = rw_grant(*q, sseq, kind, seq, &mine);
      if (mine) {
        rw_table_unlock();
        return Sys::ok(bits);
      }
    }
  }

  rw_enqueue(*q, kind, &self);
  rw_table_unlock();
  while (!self.granted.load(std::memory_order_acquire))
    syscall(SYS_futex, &self.granted, FUTEX_WAIT_PRIVATE, 0, nullptr, nullptr, 0);
  return Sys::ok(self.bits);
}

Sys psynch_rw_unlock(const uint64_t* a) {
  uint32_t lgen = static_cast<uint32_t>(a[1]), ugen = static_cast<uint32_t>(a[2]);
  uint32_t rw_wc = static_cast<uint32_t>(a[3]);
  uint32_t seq = lgen & kRwCount;

  rw_table_lock();
  RwQueue* q = rw_queue(a[0]);
  if (!q) {
    rw_table_unlock();
    logf("psynch rwlock %#llx: every queue is in use", static_cast<unsigned long long>(a[0]));
    return Sys::fail(d::ENOMEM_);
  }
  bool init = rw_check_init(*q, lgen);
  uint32_t bits = 0;
  if (q->last_unlock_seq == kRwlI || !rw_lower(ugen, q->last_unlock_seq)) {
    uint32_t want = rw_diff(lgen, ugen);
    uint32_t have = rw_count_to(*q, 0, seq);
    if (have < want) have += rw_count_to(*q, 1, seq);
    if (have == 0 || have < want) {
      if ((q->prepost_sseq & kRwsS) || rw_higher(rw_wc, q->prepost_sseq) || rw_same(rw_wc, q->prepost_sseq)) {
        q->prepost_count = want - have;
        q->prepost_lseq = seq;
        q->prepost_sseq = rw_wc;
        bits = lgen;
      }
    } else {
      if (init) q->init_cleared = false;
      q->prepost_count = 0, q->prepost_lseq = 0, q->prepost_sseq = kRwsS;
      bits = rw_grant(*q, rw_wc, -1, 0, nullptr);
    }
  }
  rw_table_unlock();
  return Sys::ok(bits);
}

struct UlockWaiters {
  uint64_t addr;
  int32_t n;
};
constexpr int kUlockSlots = 512;
UlockWaiters g_ulock_waiters[kUlockSlots];
std::atomic<int> g_ulock_waiters_lock{0};

}

void init_status_lock() { g_status_lock = new (shm::alloc(sizeof(shm::Lock))) shm::Lock(); }

void reset_sync_after_fork() {
  bsd_aio::reset();
  memobj::reset_lock_after_fork();
  vm::reset_reclaim_lock_after_fork();
  for (auto& w : g_ulock_waiters) w = {0, 0};
  g_ulock_waiters_lock.store(0);
  for (auto& g : g_mutex_grants) {
    g.addr.store(0);
    g.grants.store(0);
  }
  for (auto& q : g_rw_queues) q = RwQueue{};
  g_rw_lock.store(0);
}

namespace {

Sys psynch_mutexwait(uint64_t m) {
  MutexGrant* g = mutex_slot(m);
  if (!g) return Sys::fail(d::ENOMEM_);
  while (true) {
    uint32_t v = g->grants.load();
    if (v > 0) {
      if (g->grants.compare_exchange_weak(v, v - 1)) return Sys::ok(0);
      continue;
    }
    syscall(SYS_futex, &g->grants, FUTEX_WAIT_PRIVATE, 0, nullptr, nullptr, 0);
  }
}

Sys psynch_mutexdrop(uint64_t m) {
  MutexGrant* g = mutex_slot(m);
  if (!g) return Sys::fail(d::ENOMEM_);
  g->grants.fetch_add(1);
  syscall(SYS_futex, &g->grants, FUTEX_WAKE_PRIVATE, 1, nullptr, nullptr, 0);
  return Sys::ok(0);
}

void ulock_waiters_lock() {
  while (g_ulock_waiters_lock.exchange(1, std::memory_order_acquire)) sched_yield();
}
void ulock_waiters_unlock() { g_ulock_waiters_lock.store(0, std::memory_order_release); }

void ulock_waiter_enter(uint64_t addr) {
  ulock_waiters_lock();
  int free_slot = -1;
  for (int i = 0; i < kUlockSlots; ++i) {
    if (g_ulock_waiters[i].n > 0 && g_ulock_waiters[i].addr == addr) {
      ++g_ulock_waiters[i].n;
      ulock_waiters_unlock();
      return;
    }
    if (free_slot < 0 && g_ulock_waiters[i].n == 0) free_slot = i;
  }
  if (free_slot >= 0) g_ulock_waiters[free_slot] = {addr, 1};
  ulock_waiters_unlock();
}

int ulock_waiter_leave(uint64_t addr) {
  ulock_waiters_lock();
  int left = 0;
  for (auto& w : g_ulock_waiters)
    if (w.n > 0 && w.addr == addr) {
      left = --w.n;
      break;
    }
  ulock_waiters_unlock();
  return left;
}

Sys do_ulock_wait(uint32_t op, uint64_t addr, uint64_t value, uint64_t timeout_ns) {
  uint32_t type = op & 0xFF;
  bool shared = ulock_shared(type);
  if (!vm::range_in_guest(addr, ulock_64(type) ? 8 : 4)) return ulock_result(op, d::EFAULT_);
  if (ulock_64(type)) {
    uint64_t cur;
    memcpy(&cur, gp<uint8_t>(addr), 8);
    if (cur != value) return ulock_result(op, 0);
  }
  struct timespec ts, *tp = nullptr;
  if (timeout_ns) {
    ts.tv_sec = static_cast<time_t>(timeout_ns / 1000000000ull);
    ts.tv_nsec = static_cast<long>(timeout_ns % 1000000000ull);
    tp = &ts;
  }
  bool unfair = type == 2 || type == 4;
  if (type == 2) ulock_waiter_enter(addr);
  long r = syscall(SYS_futex, addr, shared ? FUTEX_WAIT : FUTEX_WAIT_PRIVATE,
                   static_cast<uint32_t>(value), tp, 0, 0);
  int err = r < 0 ? errno : 0;
  uint64_t left = type == 2 ? static_cast<uint64_t>(ulock_waiter_leave(addr)) : 1;
  if (err == ETIMEDOUT) return ulock_result(op, d::ETIMEDOUT_);
  if (err == EINTR) return ulock_result(op, d::EINTR_);
  if (err && err != EAGAIN) return ulock_result(op, d::err(err));
  return unfair ? Sys::ok(left) : ulock_result(op, 0);
}

Sys do_ulock_wake(uint32_t op, uint64_t addr) {
  uint32_t type = op & 0xFF;
  bool shared = ulock_shared(type);
  bool all = op & 0x100;
  long r = syscall(SYS_futex, addr, shared ? FUTEX_WAKE : FUTEX_WAKE_PRIVATE, all ? 0x7fffffff : 1, 0, 0, 0);
  if (r < 0) return ulock_result(op, d::err(errno));
  if (r == 0) return ulock_result(op, d::ENOENT_);
  return ulock_result(op, 0);
}

[[noreturn]] void do_exit(int status) {
  ILOG(kTrap, "exit(%d)", status);
  proc::on_exit(status << 8);
  _exit(status);
}

Sys eventlink_result(uint64_t kr, uint64_t count) {
  return Sys::ok(kr << 56 | (count & 0x00FFFFFFFFFFFFFFull));
}

Sys eventlink_wait_trap(const uint64_t* a, bool signal) {
  const uint64_t deadline = a[signal ? 3 : 2], option = a[signal ? 5 : 4];
  int64_t timeout_ns = -1;
  if (option & 1) {
    timeout_ns = 0;
  } else if (deadline) {
    const uint64_t now = commpage::absolute_time();
    if (deadline <= now) {
      timeout_ns = 0;
    } else {
      const unsigned __int128 ns = static_cast<unsigned __int128>(deadline - now) * commpage::kTimebaseNumer /
                                   commpage::kTimebaseDenom;
      timeout_ns = ns > INT64_MAX ? -1 : static_cast<int64_t>(ns);
    }
  }
  uint64_t count = a[1];
  uint64_t kr = ipc::eventlink_wait(static_cast<uint32_t>(a[0]), &count, signal, timeout_ns);
  return eventlink_result(kr, count);
}

}

static bool is_loopback_addr(const sockaddr_storage& ss) {
  if (ss.ss_family == AF_INET)
    return (ntohl(reinterpret_cast<const sockaddr_in&>(ss).sin_addr.s_addr) >> 24) == 127;
  if (ss.ss_family == AF_INET6) {
    const in6_addr& a6 = reinterpret_cast<const sockaddr_in6&>(ss).sin6_addr;
    static constexpr uint8_t kV6Lo[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    static constexpr uint8_t kV4Map[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
    return memcmp(a6.s6_addr, kV6Lo, 16) == 0 ||
           (memcmp(a6.s6_addr, kV4Map, 12) == 0 && a6.s6_addr[12] == 127);
  }
  return false;
}

static bool is_loopback_darwin_addr(uint64_t addr, uint64_t len) {
  if (!addr || len < 8 || !vm::range_in_guest(addr, len < 28 ? len : 28)) return false;
  const auto* p = gp<uint8_t>(addr);
  uint8_t af = p[1];
  if (af == 2 && len >= 8) return p[4] == 127;
  if (af == 30 && len >= 24) {
    static constexpr uint8_t kV6Lo[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    static constexpr uint8_t kV4Map[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
    return memcmp(p + 8, kV6Lo, 16) == 0 || (memcmp(p + 8, kV4Map, 12) == 0 && p[20] == 127);
  }
  return false;
}

static Sys transfer(int fd, bool write, Sys result, uint64_t darwin_peer = 0, uint64_t darwin_peer_len = 0) {
  if (result.err || !result.v0 || !identity::mac()) return result;
  struct stat st{};
  if (fstat(fd, &st)) return result;
  if (S_ISREG(st.st_mode)) {
    auto& t = proc::transfers();
    (write ? t.writes : t.reads).fetch_add(1, std::memory_order_relaxed);
    (write ? t.written_bytes : t.read_bytes).fetch_add(result.v0, std::memory_order_relaxed);
  } else if (S_ISSOCK(st.st_mode)) {
    int domain = 0, type = 0;
    socklen_t len = sizeof domain;
    if (!getsockopt(fd, SOL_SOCKET, SO_DOMAIN, &domain, &len) && (domain == AF_INET || domain == AF_INET6)) {
      len = sizeof type;
      bool is_tcp = getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &len) == 0 && type == SOCK_STREAM;
      bool is_lo = is_loopback_darwin_addr(darwin_peer, darwin_peer_len);
      if (!is_lo) {
        sockaddr_storage ss{};
        socklen_t slen = sizeof ss;
        if (getpeername(fd, reinterpret_cast<sockaddr*>(&ss), &slen) == 0) {
          is_lo = is_loopback_addr(ss);
        } else {
          slen = sizeof ss;
          if (getsockname(fd, reinterpret_cast<sockaddr*>(&ss), &slen) == 0) is_lo = is_loopback_addr(ss);
        }
      }
      uint64_t pkts = is_tcp ? (result.v0 + 1459) / 1460 : 1;
      if (!pkts) pkts = 1;
      proc::record_net(is_tcp, write, is_lo, result.v0, pkts);
    }
  }
  return result;
}

Sys bsd(Ctx& c, int n, const uint64_t* a) {
  switch (n) {
    case 0x7f10: {
      if (!log_on(Log::kFrames)) return Sys::ok(idroid::vt::bridge(a));
      timespec begin{}, end{};
      clock_gettime(CLOCK_MONOTONIC, &begin);
      auto result = idroid::vt::bridge(a);
      clock_gettime(CLOCK_MONOTONIC, &end);
      logf("screen vt us %lld %lld %llu", begin.tv_sec * 1000000LL + begin.tv_nsec / 1000,
           (end.tv_sec - begin.tv_sec) * 1000000LL + (end.tv_nsec - begin.tv_nsec) / 1000,
           (unsigned long long)a[0]);
      return Sys::ok(result);
    }
    case B_exit: do_exit(static_cast<int>(a[0]));
    case B_read: case B_read_nocancel: {
      ssize_t r = read(static_cast<int>(a[0]), gp<void>(a[1]), a[2]);
      if (r < 0 && errno == EFAULT && memobj::prepare_write(a[1], a[2]))
        r = read(static_cast<int>(a[0]), gp<void>(a[1]), a[2]);
      return transfer(a[0], false, host(r));
    }
    case B_write: case B_write_nocancel: case B_guarded_write_np: {
      int fd = static_cast<int>(a[0]);
      if (torch::is_inherited_writable(fd)) return Sys::fail(d::EPERM_);
      bool guarded = n == B_guarded_write_np;
      const uint64_t* args = a + (guarded ? 2 : 1);
      void* buf = gp<void>(args[0]);
      size_t len = args[1];
      bool dgram = local_dgram(fd);
      if (dgram && net_route_fd(fd)) return net_route_write(fd, args[0], len);
      if (dgram && net_ctl_fd(fd)) {
        if (len > 65536) return Sys::fail(d::EINVAL_);
        if (len && !vm::range_in_guest(args[0], len)) return Sys::fail(d::EFAULT_);
        return net_ctl_write(fd, buf, len);
      }
      if (!guarded && log_on(Log::kTrap) && len < 1024) {
        char t[200];
        size_t m = len < sizeof t - 1 ? len : sizeof t - 1;
        memcpy(t, buf, m);
        for (size_t q = 0; q < m; ++q) if (t[q] < 0x20 || t[q] > 0x7e) t[q] = '.';
        t[m] = 0;
        logf("  write fd %d: %s", fd, t);
      }
      if (dgram) {
        iovec iov{buf, len};
        return net_dgram_write(fd, &iov, 1);
      }
      long r = pipe_write(fd, [&] { return write(fd, buf, len); },
                          [len](size_t written) { return written < len; });
      if (!guarded && r < 0 && errno == EBADF && (fd == 1 || fd == 2)) {
        logf("[pid %d fd %d] %.*s", proc::self_pid(), fd,
             static_cast<int>(len > 900 ? 900 : len), static_cast<char*>(buf));
      }
      return transfer(fd, true, host(r));
    }
    case B_pread: case B_pread_nocancel: {
      ssize_t r = pread(static_cast<int>(a[0]), gp<void>(a[1]), a[2], static_cast<off_t>(a[3]));
      if (r < 0 && errno == EFAULT && memobj::prepare_write(a[1], a[2]))
        r = pread(static_cast<int>(a[0]), gp<void>(a[1]), a[2], static_cast<off_t>(a[3]));
      return transfer(a[0], false, host(r));
    }
    case B_pwrite: case B_pwrite_nocancel:
      return transfer(a[0], true, host(pwrite(static_cast<int>(a[0]), gp<void>(a[1]), a[2], static_cast<off_t>(a[3]))));
    case B_preadv: case B_preadv_nocancel:
      return transfer(a[0], false, host(preadv(static_cast<int>(a[0]), gp<iovec>(a[1]), static_cast<int>(a[2]), static_cast<off_t>(a[3]))));
    case B_pwritev: case B_pwritev_nocancel:
      return transfer(a[0], true, host(pwritev(static_cast<int>(a[0]), gp<iovec>(a[1]), static_cast<int>(a[2]), static_cast<off_t>(a[3]))));
    case B_guarded_pwrite_np:
      return transfer(a[0], true, host(pwrite(static_cast<int>(a[0]), gp<void>(a[2]), a[3], static_cast<off_t>(a[4]))));
    case B_readv: case B_readv_nocancel: {
      auto* iov = gp<iovec>(a[1]);
      int cnt = static_cast<int>(a[2]);
      ssize_t r = readv(static_cast<int>(a[0]), iov, cnt);
      if (r < 0 && errno == EFAULT && cnt > 0 && cnt <= 1024) {
        bool hit = false;
        for (int i = 0; i < cnt; ++i)
          hit |= memobj::prepare_write(reinterpret_cast<uint64_t>(iov[i].iov_base), iov[i].iov_len);
        if (hit) r = readv(static_cast<int>(a[0]), iov, cnt);
      }
      return transfer(a[0], false, host(r));
    }
    case B_writev: case B_writev_nocancel: case B_guarded_writev_np: {
      int fd = static_cast<int>(a[0]);
      if (torch::is_inherited_writable(fd)) return Sys::fail(d::EPERM_);
      bool guarded = n == B_guarded_writev_np;
      const uint64_t* args = a + (guarded ? 2 : 1);
      auto* v = gp<iovec>(args[0]);
      int count = static_cast<int>(args[1]);
      bool dgram = local_dgram(fd);
      if (dgram && net_ctl_fd(fd)) {
        if (count < 0 || count > 64 || (count > 0 && !vm::range_in_guest(args[0], static_cast<size_t>(count) * sizeof(iovec))))
          return Sys::fail(d::EINVAL_);
        std::vector<uint8_t> flat;
        for (int k = 0; k < count; ++k) {
          if (v[k].iov_len > 65536 - flat.size()) return Sys::fail(d::EINVAL_);
          uint64_t base = reinterpret_cast<uint64_t>(v[k].iov_base);
          if (v[k].iov_len && !vm::range_in_guest(base, v[k].iov_len)) return Sys::fail(d::EFAULT_);
          const auto* p = static_cast<const uint8_t*>(v[k].iov_base);
          flat.insert(flat.end(), p, p + v[k].iov_len);
        }
        return net_ctl_write(fd, flat.data(), flat.size());
      }
      if (count <= 0 || count > 1024)
        return dgram ? Sys::fail(d::EINVAL_) : host(writev(fd, v, count));
      if (!guarded && log_on(Log::kTrap) && (fd == 1 || fd == 2)) {
        for (int k = 0; k < count && k < 8; ++k) {
          char t[600];
          size_t m = v[k].iov_len < sizeof t - 1 ? v[k].iov_len : sizeof t - 1;
          memcpy(t, v[k].iov_base, m);
          for (size_t q = 0; q < m; ++q) if (t[q] < 0x20 || t[q] > 0x7e) t[q] = '.';
          t[m] = 0;
          logf("  writev fd %d: %s", fd, t);
        }
      }
      if (dgram) return net_dgram_write(fd, v, count);
      auto short_write = [&](size_t written) {


        for (int i = 0; i < count; ++i) {
          iovec part;
          if (!copy_in(&part, args[0] + i * sizeof part, sizeof part)) return false;
          if (part.iov_len > written) return true;
          written -= part.iov_len;
        }
        return false;
      };
      return transfer(fd, true, host(pipe_write(fd, [&] {
        long r = writev(fd, v, count);
        if (r >= 128 && log_on(Log::kFrames) && count && strstr(g_exe_path, "/airplayd")) {
          const auto& hdr = v[0];
          if (hdr.iov_len == 128 && static_cast<const uint8_t*>(hdr.iov_base)[4] <= 1) {
            timespec t{};
            clock_gettime(CLOCK_MONOTONIC, &t);
            logf("screen send us %lld %ld", t.tv_sec * 1000000LL + t.tv_nsec / 1000, r);
            screen_tcp_sample(fd, t.tv_sec * 1000000LL + t.tv_nsec / 1000);
          }
        }
        return r;
      }, short_write)));
    }
    case B_guarded_close_np:
    case B_close: case B_close_nocancel: {
      int fd = static_cast<int>(a[0]);
      if (fd == kLogFd || fileport::is_endpoint(fd) || proc::is_image_fd(fd)) return Sys::fail(d::EBADF_);
      if (fd >= 0) {
        if (int err = kevent::fd_closed(fd)) return Sys::fail(err);
        bluetooth::closing(fd);
        bluetooth::audio_nexus.closing(fd);
        net_fd_closed(fd);
      }
      int lo = fd >= 0 ? net_lo_closing(fd) : -1;
      Sys r = host(close(fd));
      net_lo_closed(lo);
      return r;
    }
    case B_lseek: return host(lseek(static_cast<int>(a[0]), static_cast<off_t>(a[1]), static_cast<int>(a[2])));
    case B_change_fdguard_np: {
      int fd = static_cast<int>(a[0]);
      if (a[5] && !vm::range_in_guest(a[5], sizeof(int))) return Sys::fail(d::EFAULT_);
      int old_flags = fcntl(fd, F_GETFD);
      if (old_flags < 0) return Sys::fail(d::err(errno));
      int new_flags = old_flags;
      if (a[3] && (a[4] & 2 )) {
        new_flags = FD_CLOEXEC;
      } else if (!a[3]) {
        new_flags = a[5] ? (*gp<int>(a[5]) & FD_CLOEXEC) : 0;
      }
      if (new_flags != old_flags && fcntl(fd, F_SETFD, new_flags) < 0) return Sys::fail(d::err(errno));
      if (a[5]) *gp<int>(a[5]) = old_flags;
      return Sys::ok();
    }
    case B_guarded_open_np: return do_open(d::AT_FDCWD_, a[0], static_cast<int>(a[3]), static_cast<int>(a[4]));
    case B_guarded_open_dprotected_np: return do_open(d::AT_FDCWD_, a[0], static_cast<int>(a[3]), static_cast<int>(a[6]));
    case B_open: case B_open_nocancel: return do_open(d::AT_FDCWD_, a[0], static_cast<int>(a[1]), static_cast<int>(a[2]));
    case B_open_dprotected_np: return do_open(d::AT_FDCWD_, a[0], static_cast<int>(a[1]), static_cast<int>(a[4]));
    case B_openat_dprotected_np: return do_open(static_cast<int64_t>(a[0]), a[1], static_cast<int>(a[2]), static_cast<int>(a[5]));
    case B_open_extended: return do_open(d::AT_FDCWD_, a[0], static_cast<int>(a[1]), static_cast<int>(a[4]));
    case B_openat: case B_openat_nocancel: return do_open(static_cast<int64_t>(a[0]), a[1], static_cast<int>(a[2]), static_cast<int>(a[3]));
    case B_dup: return duplicated(static_cast<int>(a[0]), dup(static_cast<int>(a[0])));
    case B_dup2: {
      int from = static_cast<int>(a[0]), to = static_cast<int>(a[1]), lo = -1;
      if (to == kLogFd || fileport::is_endpoint(to) || proc::is_image_fd(to)) return Sys::fail(d::EBADF_);
      if (from != to && to >= 0 && fcntl(from, F_GETFD) >= 0) {
        if (int err = kevent::fd_closed(to)) return Sys::fail(err);
        net_fd_closed(to);
        lo = net_lo_closing(to);
      }
      Sys r = duplicated(from, dup2(from, to));
      net_lo_closed(lo);
      return r;
    }
    case B_dup3: {
      int from = static_cast<int>(a[0]), to = static_cast<int>(a[1]), flags = static_cast<int>(a[2]), lo = -1;
      if (flags & ~(d::O_CLOEXEC_ | d::O_CLOFORK_)) return Sys::fail(d::EINVAL_);
      if (from == to) return Sys::fail(d::EINVAL_);
      if (to == kLogFd || fileport::is_endpoint(to) || proc::is_image_fd(to)) return Sys::fail(d::EBADF_);
      if (to >= 0 && fcntl(from, F_GETFD) >= 0) {
        if (int err = kevent::fd_closed(to)) return Sys::fail(err);
        net_fd_closed(to);
        lo = net_lo_closing(to);
      }
      Sys r = duplicated(from, dup3(from, to, (flags & d::O_CLOEXEC_) ? O_CLOEXEC : 0),
                         flags & d::O_CLOFORK_);
      net_lo_closed(lo);
      return r;
    }
    case B_fstat64: {
      int fd = static_cast<int>(a[0]);
      struct stat st;
      if (fstat(fd, &st) != 0) return Sys::fail(d::err(errno));
      char hp_buf[path::kMax];
      const char* hp = nullptr;
      if (S_ISREG(st.st_mode) || S_ISDIR(st.st_mode) || S_ISLNK(st.st_mode)) {
        char proc[64];
        snprintf(proc, sizeof proc, "/proc/self/fd/%d", fd);
        ssize_t n = readlink(proc, hp_buf, sizeof hp_buf - 1);
        if (n > 0) { hp_buf[n] = 0; hp = hp_buf; }
      }
      uint32_t rdev;
      if (S_ISREG(st.st_mode) && host_path_is_disk(hp, &rdev)) {
        disk_stat(&st, true, rdev);
        d::stat_from_linux(st, gp<d::stat64_>(a[1]));
        gp<d::stat64_>(a[1])->rdev = static_cast<int32_t>(rdev);
        return Sys::ok();
      }
      d::apply_guest_mode(st, hp, fd);
      d::stat_from_linux(st, gp<d::stat64_>(a[1]));
      gp<d::stat64_>(a[1])->flags = d::get_guest_flags(hp, fd);
      if (S_ISREG(st.st_mode) || S_ISDIR(st.st_mode)) {
        int32_t dev = hp ? volume_dev(hp) : volume_dev(fd);
        if (dev >= 0) gp<d::stat64_>(a[1])->dev = dev;
      }
      return Sys::ok();
    }
    case B_stat64: case B_lstat64: case B_stat64_extended: case B_lstat64_extended: {
      char hp[path::kMax];
      bool follow = n == B_stat64 || n == B_stat64_extended;
      struct stat st;
      bool have_st = false;
      if (int e = follow ? path::resolve_stat(gstr(a[0]), true, hp, &st, &have_st)
                         : path::resolve(gstr(a[0]), false, hp))
        return Sys::fail(e);
      Sys r = do_stat(hp, follow, a[1], have_st ? &st : nullptr);
      if (!r.err && (n == B_stat64_extended || n == B_lstat64_extended) && a[3]) memset(gp<void>(a[3]), 0, 8);
      return r;
    }
    case B_fstat64_extended: {
      uint64_t args[2] = {a[0], a[1]};
      Sys r = bsd(c, B_fstat64, args);
      if (!r.err && a[3]) memset(gp<void>(a[3]), 0, 8);
      return r;
    }
    case B_fstatat64: {
      char hp[path::kMax];
      bool follow = !(a[3] & d::AT_SYMLINK_NOFOLLOW_);
      struct stat st;
      bool have_st = false;
      if (int e = at_path(static_cast<int64_t>(a[0]), a[1], follow, hp,
                          follow ? &st : nullptr, follow ? &have_st : nullptr))
        return Sys::fail(e);
      return do_stat(hp, follow, a[2], have_st ? &st : nullptr);
    }
    case B_access: case B_faccessat: {
      char hp[path::kMax];
      int e = n == B_access ? path::resolve(gstr(a[0]), true, hp)
                            : at_path(static_cast<int64_t>(a[0]), a[1], true, hp);
      if (e) return Sys::fail(e);
      bool raw;
      uint32_t rdev;
      if (disk_node(hp, &raw, &rdev, nullptr)) return Sys::ok();
      int amode = static_cast<int>(n == B_access ? a[1] : a[2]) & 7;
      if (!strcmp(hp, torch::kDevice)) {
        return (amode & X_OK) ? Sys::fail(d::EACCES_) : Sys::ok();
      }
      if ((amode & W_OK) && d::is_macos_sealed_host_path(hp)) return Sys::fail(d::EROFS_);
      const bool use_eff = n == B_faccessat && (a[3] & d::AT_EACCESS_);
      int r = access_guest(hp, amode, use_eff);
      return r ? Sys::fail(r) : Sys::ok();
    }
    case B_access_extended: {
      const uint8_t* base = gp<uint8_t>(a[0]);
      uint32_t first;
      memcpy(&first, base, 4);
      uint32_t count = first / 16;
      if (!count || first > a[1]) return Sys::fail(d::EINVAL_);
      const char* name = nullptr;
      for (uint32_t i = 0; i < count; ++i) {
        uint32_t off;
        int32_t flags;
        memcpy(&off, base + i * 16, 4);
        memcpy(&flags, base + i * 16 + 4, 4);
        if (off) name = reinterpret_cast<const char*>(base + off);
        int32_t res = d::EINVAL_;
        char hp[path::kMax];
        if (name && !(res = path::resolve(name, true, hp))) {
          int mode = 0;
          if (flags & ((1 << 9) | 4)) mode |= R_OK;
          if (flags & ((1 << 11) | 1)) mode |= X_OK;
          if (flags & (0x1ff400 | 2) & ~(1 << 11)) mode |= W_OK;
          if ((mode & W_OK) && d::is_macos_sealed_host_path(hp)) res = d::EROFS_;
          else res = access_guest(hp, mode, true);
        }
        if (a[2]) memcpy(gp<uint8_t>(a[2]) + i * 4, &res, 4);
      }
      return Sys::ok();
    }
    case B_readlink: case B_readlinkat: {
      char hp[path::kMax];
      int e = n == B_readlink ? path::resolve(gstr(a[0]), false, hp)
                              : at_path(static_cast<int64_t>(a[0]), a[1], false, hp);
      if (e) return Sys::fail(e);
      return n == B_readlink ? host(readlink(hp, gp<char>(a[1]), a[2]))
                             : host(readlink(hp, gp<char>(a[2]), a[3]));
    }
    case B_getdirentries64: return do_getdirentries64(a);
    case B_fcntl: case B_fcntl_nocancel: return do_fcntl(a);
    case B_ioctl: {
      const uint32_t req = static_cast<uint32_t>(a[1]);
      const int fd = static_cast<int>(a[0]);
      if (req == 0x40487413u || req == 0x80487414u || req == 0x80487415u || req == 0x80487416u)
        return do_ioctl_termios(fd, req, a[2]);
      if (req == 0x40087468u)
        return host(ioctl(fd, 0x5413, gp<void>(a[2])));
      if (req == 0x80087467u)
        return host(ioctl(fd, 0x5414, gp<void>(a[2])));
      if (req == 0x20007454u)
        return Sys::ok();
      if (req == 0x20007452u) {
        int unlock = 0;
        return host(ioctl(fd, 0x40045431u, &unlock));
      }
      if (req == 0x40807453u) {
        unsigned int ptn = 0;
        if (ioctl(fd, 0x80045430u, &ptn) != 0) return Sys::fail(d::err(errno));
        char pty[128] = {};
        snprintf(pty, sizeof pty, "/dev/pts/%u", ptn);
        if (a[2]) memcpy(gp<void>(a[2]), pty, sizeof pty);
        return Sys::ok();
      }
      if (req == 0x20007461u)
        return host(ioctl(fd, 0x540Eu, 0));
      if (req == 0x40047477u) {
        if (!a[2]) return Sys::fail(d::EFAULT_);
        pid_t hpgrp = 0;
        if (ioctl(fd, 0x540Fu, &hpgrp) != 0) return Sys::fail(d::err(errno));
        int32_t gpgrp = proc::guest_pgid_of_host(static_cast<int32_t>(hpgrp));
        memcpy(gp<void>(a[2]), &gpgrp, 4);
        return Sys::ok();
      }
      if (req == 0x80047476u) {
        if (!a[2]) return Sys::fail(d::EFAULT_);
        int32_t gpgrp = 0;
        memcpy(&gpgrp, gp<void>(a[2]), 4);
        if (gpgrp <= 0) return Sys::fail(d::EINVAL_);
        pid_t hpgrp = proc::host_pgid_of_guest(gpgrp);
        if (hpgrp <= 0) return Sys::fail(d::EPERM_);
        return host(ioctl(fd, 0x5410u, &hpgrp));
      }
      Sys net_res;
      if (wifi::handle_ioctl(fd, req, a[2], &net_res)) return net_res;
      if (net_ioctl(fd, req, a[2], &net_res)) return net_res;
      switch (req) {
        case 0x800c6502u: {
          if (wifi::enabled() && wifi::set_kev_filter(fd, a[2], &net_res)) return net_res;
          return Sys::ok();
        }
        case 0xc0644e03u: {
          if (!a[2] || !vm::range_in_guest(a[2], 100)) return Sys::fail(d::EFAULT_);
          const char* name = gp<char>(a[2]) + 4;
          uint32_t id = !strncmp(name, "com.apple.network.statistics", 96) ? 2u : 1u;
          memcpy(gp<void>(a[2]), &id, 4);
          return Sys::ok();
        }
        case 0x80187301u: {
          if (!a[2]) return Sys::fail(d::EFAULT_);
          uint64_t out_fd_ptr = 0;
          memcpy(&out_fd_ptr, gp<uint8_t>(a[2]) + 16, 8);
          if (!out_fd_ptr) return Sys::fail(d::EINVAL_);
          int pfd[2];
          if (pipe2(pfd, O_CLOEXEC) != 0) return Sys::fail(d::err(errno));
          static int g_fsevents_wr[8];
          static int g_fsevents_n = 0;
          if (g_fsevents_n < 8) g_fsevents_wr[g_fsevents_n++] = pfd[1];
          int32_t rfd = pfd[0];
          memcpy(gp<uint8_t>(out_fd_ptr), &rfd, 4);
          return Sys::ok();
        }
        case 0x8004667eu: {
          int fd = static_cast<int>(a[0]), on = 0;
          memcpy(&on, gp<void>(a[2]), 4);
          shm::Hold hold(*g_status_lock);
          int fl = fcntl(fd, F_GETFL);
          if (fl < 0) return Sys::fail(d::err(errno));
          return host(fcntl(fd, F_SETFL, on ? fl | O_NONBLOCK : fl & ~O_NONBLOCK));
        }
        case 0x4004667fu:
          return host(ioctl(static_cast<int>(a[0]), 0x541B, gp<void>(a[2])));
        case 0x20006601u:
          return host(fcntl(static_cast<int>(a[0]), F_SETFD, FD_CLOEXEC));
        case 0x20006602u:
          return host(fcntl(static_cast<int>(a[0]), F_SETFD, 0));
        case 0x40046501u:
          if (a[2]) memset(gp<void>(a[2]), 0, 4);
          return Sys::ok();
      }
      if (struct stat img; (static_cast<uint32_t>(a[1]) & 0xff00) == ('d' << 8) &&
                           fd_is_disk(static_cast<int>(a[0]), &img)) {
        constexpr uint32_t kBlock = 4096;
        switch (static_cast<uint32_t>(a[1])) {
          case 0x40046418u:
          case 0x4004644du:
            memcpy(gp<void>(a[2]), &kBlock, 4);
            return Sys::ok();
          case 0x40086419u: {
            uint64_t count = static_cast<uint64_t>(img.st_size) / kBlock;
            memcpy(gp<void>(a[2]), &count, 8);
            return Sys::ok();
          }
          case 0x20006416u:
            return host(fsync(static_cast<int>(a[0])));
          case 0x4004644cu: {
            uint32_t features = 0x10;
            memcpy(gp<void>(a[2]), &features, 4);
            return Sys::ok();
          }
          case 0x4004644fu: {
            uint32_t yes = 1;
            memcpy(gp<void>(a[2]), &yes, 4);
            return Sys::ok();
          }
          case 0x8010641fu: {
            uint64_t extents;
            uint32_t count;
            memcpy(&extents, gp<void>(a[2]), 8);
            memcpy(&count, gp<uint8_t>(a[2]) + 8, 4);
            for (uint32_t k = 0; k < count; ++k) {
              uint64_t ext[2];
              memcpy(ext, gp<uint8_t>(extents) + 16ull * k, 16);
              if (fallocate(static_cast<int>(a[0]), FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE,
                            static_cast<off_t>(ext[0]), static_cast<off_t>(ext[1])) != 0)
                return Sys::fail(d::err(errno));
            }
            return Sys::ok();
          }
        }
      }
      ILOG(kMissing, "ioctl %#llx", (unsigned long long)a[1]);
      return Sys::fail(d::ENOTTY_);
    }

    case B_mmap: return do_mmap(a);
    case B_munmap: {
      uint64_t addr = a[0], len = vm::round_up(a[1]);
      if ((addr & (vm::kPage - 1)) || !vm::range_in_guest(addr, len)) return Sys::fail(d::EINVAL_);
      vm::release(addr, len);
      return Sys::ok();
    }
    case B_mprotect: {
      uint64_t addr = vm::round_down(a[0]), len = vm::round_up(a[0] + a[1] - addr);
      if (!vm::range_in_guest(addr, len)) return Sys::fail(d::EINVAL_);
      int prot = linux_prot(a[2]);
      if (prot & PROT_WRITE) vm::note_ro_cache_write(addr, len);
      memobj::on_protect(addr, len, prot);
      Sys r = host(mprotect(reinterpret_cast<void*>(addr), len, prot));
      memobj::bump_maps_gen();
      return r;
    }
    case B_mincore: {
      if (!a[1]) return Sys::ok();
      uint64_t end = a[0] + a[1];
      uint64_t lo = vm::round_down(a[0]), hi = vm::round_up(end);
      if (end < a[0] || hi < end) return Sys::fail(d::EINVAL_);
      uint64_t pages = (hi - lo) / vm::kPage;
      auto copy_out = [](uint64_t dst, const uint8_t* src, size_t n) {
        if (!vm::range_in_guest(dst, n)) return false;
        iovec local{const_cast<uint8_t*>(src), n}, remote{reinterpret_cast<void*>(dst), n};
        auto write = [&] { return process_vm_writev(getpid(), &local, 1, &remote, 1, 0) == static_cast<ssize_t>(n); };
        return write() || (memobj::prepare_write(dst, n) && write());
      };
      uint8_t out[256];
      size_t filled = 0;
      uint64_t written = 0;
      long host_page = sysconf(_SC_PAGESIZE);
      uint64_t per = vm::kPage / static_cast<uint64_t>(host_page);
      for (uint64_t i = 0; i < pages; ++i) {
        unsigned char hv[16] = {};
        bool in = false, mapped = false;
        uint64_t page = lo + i * vm::kPage;
        if (per <= sizeof hv && vm::range_in_guest(page, vm::kPage) && !vm::is_free(page, vm::kPage)) {
          for (uint64_t k = 0; k < per; ++k) {
            void* at = reinterpret_cast<void*>(page + k * static_cast<uint64_t>(host_page));
            if (::mincore(at, static_cast<size_t>(host_page), hv + k) == 0) {
              mapped = true;
              in |= hv[k] & 1;
            }
          }
        }
        out[filled++] = mapped ? (in ? 1 : 0) : 0x80;
        if (filled == sizeof out || i + 1 == pages) {
          if (!copy_out(a[2] + written, out, filled)) return Sys::fail(d::EFAULT_);
          written += filled;
          filled = 0;
        }
      }
      return Sys::ok();
    }
    case B_madvise: {
      if (a[2] == 11 && a[1]) {
        if (!vm::range_in_guest(a[0], a[1])) return Sys::fail(d::EINVAL_);
        const uint64_t lo = vm::round_down(a[0]);
        switch (memobj::zero(lo, vm::round_up(a[0] + a[1]) - lo)) {
          case 0: break;
          case 2: return Sys::fail(d::EPERM_);
          case 6: return Sys::fail(d::ENOMEM_);
          case 8: return Sys::fail(d::ENOTSUP_);
          default: return Sys::fail(d::EINVAL_);
        }
      }
      if ((a[2] == 5 || a[2] == 7) && a[1] && vm::range_in_guest(a[0], a[1])) {
        uint64_t plo = (a[0] + 4095) & ~4095ull, phi = (a[0] + a[1]) & ~4095ull;
        if (plo < phi) madvise(reinterpret_cast<void*>(plo), phi - plo, 8 );
      }
      return Sys::ok();
    }
    case B_minherit: return Sys::ok();
    case B_mlock: case B_munlock: return Sys::ok();
    case B_msync: return host(msync(reinterpret_cast<void*>(a[0]), a[1], MS_SYNC));

    case B_getpid: return Sys::ok(static_cast<uint64_t>(proc::self_pid()));
    case B_getppid: return proc::getppid();
    case B_posix_spawn: return proc::posix_spawn(c, a);
    case B_execve: return proc::execve(c, a);
    case B_fork: return proc::fork();
    case B_wait4: case B_wait4_nocancel: return proc::wait4(c, a);
    case B_pid_suspend: return proc::suspend_resume(static_cast<int32_t>(a[0]), true);
    case B_pid_resume: return proc::suspend_resume(static_cast<int32_t>(a[0]), false);
    case B_getuid: return Sys::ok(proc::cred().ruid);
    case B_geteuid: return Sys::ok(proc::cred().euid);
    case B_getgid: return Sys::ok(proc::cred().rgid);
    case B_getegid: return Sys::ok(proc::cred().egid);
    case B_issetugid: return Sys::ok(proc::cred().sugid ? 1 : 0);
    case B_thread_selfid: return Sys::ok(static_cast<uint64_t>(gettid()));
    case B_getentropy: return getrandom(gp<void>(a[0]), a[1], 0) < 0 ? Sys::fail(d::EIO_) : Sys::ok();
    case B_getitimer:
    case B_setitimer: {
      struct Time { int64_t sec; int32_t usec; int32_t pad; };
      struct Timer { Time interval, value; };
      static_assert(sizeof(Timer) == 32);
      const uint32_t which = static_cast<uint32_t>(a[0]);
      if (which > ITIMER_PROF) return Sys::fail(d::EINVAL_);
      const uint64_t in = n == B_setitimer ? a[1] : 0;
      const uint64_t out = n == B_getitimer ? a[1] : a[2];
      if (n == B_getitimer && !out) return Sys::fail(d::EFAULT_);
      Timer next{};
      if (in && !copy_in(&next, in, sizeof next)) return Sys::fail(d::EFAULT_);
      if (out) {
        itimerval old{};
        if (getitimer(static_cast<int>(which), &old) < 0) return host(-1);
        Timer t = {{old.it_interval.tv_sec, static_cast<int32_t>(old.it_interval.tv_usec), 0},
                   {old.it_value.tv_sec, static_cast<int32_t>(old.it_value.tv_usec), 0}};
        if (!copy_out(out, &t, sizeof t)) return Sys::fail(d::EFAULT_);
      }
      if (!in) return Sys::ok();
      auto valid = [](const Time& v) {
        return v.sec >= 0 && v.sec <= 100000000 && v.usec >= 0 && v.usec < 1000000;
      };
      if (!valid(next.value) || !valid(next.interval)) return Sys::fail(d::EINVAL_);
      itimerval host_next{{next.interval.sec, next.interval.usec}, {next.value.sec, next.value.usec}};
      if (setitimer(static_cast<int>(which), &host_next, nullptr) < 0) return host(-1);
      return Sys::ok();
    }
    case B_gettimeofday: {
      struct timeval tv;
      gettimeofday(&tv, nullptr);
      if (a[0]) {
        int64_t v[2] = {tv.tv_sec, tv.tv_usec};
        memcpy(gp<uint8_t>(a[0]), v, 16);
      }
      if (a[2]) {
        uint64_t t = commpage::absolute_time();
        memcpy(gp<uint8_t>(a[2]), &t, 8);
      }
      return Sys::ok(0, 0);
    }
    case B_getrlimit: case B_setrlimit: {
      int r = rlimit_resource(a[0]);
      if (r < 0) return Sys::fail(d::EINVAL_);
      struct rlimit rl;
      static std::atomic<uint64_t> g_nofile_cur{~0ull}, g_nofile_max{~0ull};
      if (n == B_setrlimit) {
        memcpy(&rl, gp<uint8_t>(a[1]), 16);
        if (r == RLIMIT_NOFILE) {
          g_nofile_cur.store(rl.rlim_cur, std::memory_order_relaxed);
          g_nofile_max.store(rl.rlim_max, std::memory_order_relaxed);
          return Sys::ok();
        }
        setrlimit(r, &rl);
        return Sys::ok();
      }
      if (r == RLIMIT_NOFILE) {
        uint64_t cur = g_nofile_cur.load(std::memory_order_relaxed);
        if (cur != ~0ull) {
          rl.rlim_cur = cur;
          rl.rlim_max = g_nofile_max.load(std::memory_order_relaxed);
          memcpy(gp<uint8_t>(a[1]), &rl, 16);
          return Sys::ok();
        }
      }
      if (getrlimit(r, &rl) != 0) return Sys::fail(d::err(errno));
      memcpy(gp<uint8_t>(a[1]), &rl, 16);
      return Sys::ok();
    }
    case B_sigsuspend: case B_sigsuspend_nocancel: {
      int err = guest_sigsuspend(c.th, static_cast<uint32_t>(a[0]));
      return err ? Sys::fail(err) : Sys::ok();
    }
    case B_sigaction: {
      int err = guest_sigaction(static_cast<int>(a[0]), a[1], a[2]);
      return err ? Sys::fail(err) : Sys::ok();
    }
    case B_sigprocmask: case B___pthread_sigmask: {
      int err = guest_sigprocmask(c.th, static_cast<int>(a[0]), a[1], a[2]);
      return err ? Sys::fail(err) : Sys::ok();
    }
    case B_sigaltstack: {
      int err = guest_sigaltstack(c.th, a[0], a[1]);
      return err ? Sys::fail(err) : Sys::ok();
    }
    case B___sigwait:
      return Sys::ok();
    case B_kill: return proc::kill(c, a);
    case B___pthread_kill:
      ILOG(kMissing, "%s(%llu, %llu)", bsd_name(n), (unsigned long long)a[0], (unsigned long long)a[1]);
      return Sys::ok();

    case B_shared_region_check_np:
      if (a[0] == ~0ull) return Sys::ok();
      if (!vm::range_in_guest(a[0], 8)) return Sys::fail(d::EFAULT_);
      memcpy(gp<uint8_t>(a[0]), &loader::g_cache.base, 8);
      return Sys::ok();
    case B_csops: case B_csops_audittoken: return csops(c, a);
    case B_ptrace:
      return a[0] == 31 ? Sys::ok() : Sys::fail(d::EPERM_);
    case B___mac_syscall: {
      const char* policy = gstr(a[0]);
      uint32_t call = static_cast<uint32_t>(a[1]);
      if (policy && strcmp(policy, "AMFI") == 0 && call == 90) {
        struct { uint64_t in; uint64_t out_ptr; } args;
        memcpy(&args, gp<uint8_t>(a[2]), 16);
        uint64_t out = 0x3FF;
        if (args.out_ptr) memcpy(gp<uint8_t>(args.out_ptr), &out, 8);
        return Sys::ok();
      }
      if (policy && strcmp(policy, "AMFI") == 0 && call == 102) {
        uint64_t result;
        memcpy(&result, gp<uint8_t>(a[2]) + 0x30, 8);
        if (!vm::range_in_guest(result, 4)) return Sys::fail(d::EFAULT_);
        memset(gp<uint8_t>(result), 0, 4);
        return Sys::ok();
      }
      if (policy && strcmp(policy, "Sandbox") == 0 && call == 4) {
        uint64_t args[4];
        if (!vm::range_in_guest(a[2], sizeof args)) return Sys::fail(d::EFAULT_);
        memcpy(args, gp<uint8_t>(a[2]), sizeof args);
        if (args[3] && !vm::range_in_guest(args[2], args[3])) return Sys::fail(d::EFAULT_);
        char cpath[512];
        if (!proc::container_of_pid(static_cast<int32_t>(args[0]), cpath, sizeof cpath))
          return Sys::fail(d::ENOTSUP_);
        size_t need = strlen(cpath) + 1;
        if (args[3] < need) return Sys::fail(d::ENOMEM_);
        memcpy(gp<char>(args[2]), cpath, need);
        return Sys::ok();
      }
      if (policy && strcmp(policy, "Sandbox") == 0 && call == 0x42) {
        uint64_t args[3];
        if (!vm::range_in_guest(a[2], sizeof args)) return Sys::fail(d::EFAULT_);
        memcpy(args, gp<uint8_t>(a[2]), sizeof args);
        if (args[2] && vm::range_in_guest(args[2], 1))
          proc::set_container(static_cast<int32_t>(args[0]), gstr(args[2]));
        return Sys::ok();
      }
      if (policy && strcmp(policy, "Sandbox") == 0 && (call == 0 || call == 1 || call == 0x1e)) {
        proc::set_sandboxed();
        return Sys::ok();
      }
      if (policy && strcmp(policy, "Sandbox") == 0 && call == 2) {
        uint64_t args[3];
        if (!vm::range_in_guest(a[2], sizeof args)) return Sys::fail(d::EFAULT_);
        memcpy(args, gp<uint8_t>(a[2]), sizeof args);
        if (!vm::range_in_guest(args[0], 8)) return Sys::fail(d::EFAULT_);
        uint64_t result = !args[2] && proc::sandboxed(static_cast<int32_t>(args[1]));
        memcpy(gp<uint8_t>(args[0]), &result, 8);
        return Sys::ok();
      }
      if (policy && strcmp(policy, "Sandbox") == 0 && call == 0x105) {
        uint64_t args[2];
        if (!vm::range_in_guest(a[2], sizeof args)) return Sys::fail(d::EFAULT_);
        memcpy(args, gp<uint8_t>(a[2]), sizeof args);
        int fd = static_cast<int>(args[0]);
        if (!args[1]) return Sys::fail(d::EINVAL_);
        const char* sc = gstr(args[1]);
        int r = fsetxattr(fd, "user.com.apple.rootless", sc, strlen(sc), 0);
        if (r < 0 && errno != ENOTSUP && errno != EOPNOTSUPP) return Sys::fail(d::err(errno));
        return Sys::ok();
      }
      constexpr char prefix[] =
          "0000000000000000000000000000000000000000000000000000000000000000;"
          "00;00000000;00000000;00000000;000000000000001a;";
      constexpr char container_class[] = "com.apple.sandbox.container";
      if (policy && strcmp(policy, "Sandbox") == 0 && call == 5) {
        uint64_t args[7];
        if (!vm::range_in_guest(a[2], sizeof args)) return Sys::fail(d::EFAULT_);
        memcpy(args, gp<uint8_t>(a[2]), sizeof args);
        const char* cls = args[0] ? gstr(args[0]) : "com.apple.app-sandbox.read-write";
        const char* subj = args[2] ? gstr(args[2]) : "";
        char tok[2048];
        int n = snprintf(tok, sizeof tok, "%s%s;01;0;%s", prefix, cls, subj);
        size_t len = (n > 0 && static_cast<size_t>(n) < sizeof tok) ? static_cast<size_t>(n) + 1
                                                                    : sizeof tok;
        tok[len - 1] = '\0';
        if (!copy_out(args[4], tok, len)) return Sys::fail(d::EFAULT_);
        if (n > 0 && static_cast<size_t>(n) < sizeof tok && !strcmp(cls, container_class))
          proc::issue_container(static_cast<int32_t>(args[5]), subj);
        return Sys::ok();
      }
      if (policy && strcmp(policy, "Sandbox") == 0 && call == 6) {
        uint64_t args[3];
        if (!vm::range_in_guest(a[2], sizeof args)) return Sys::fail(d::EFAULT_);
        memcpy(args, gp<uint8_t>(a[2]), sizeof args);
        if (args[2]) {
          static std::atomic<int64_t> next_ext_handle{1};
          int64_t h = next_ext_handle.fetch_add(1, std::memory_order_relaxed);
          if (!copy_out(args[2], &h, sizeof h)) return Sys::fail(d::EFAULT_);
        }
        char tok[2048];
        constexpr char suffix[] = ";01;0;";
        constexpr size_t off = sizeof prefix + sizeof container_class + sizeof suffix - 3;
        if (args[1] > off && args[1] <= sizeof tok && copy_in(tok, args[0], args[1]) &&
            !memcmp(tok, prefix, sizeof prefix - 1) &&
            !memcmp(tok + sizeof prefix - 1, container_class, sizeof container_class - 1) &&
            !memcmp(tok + off - (sizeof suffix - 1), suffix, sizeof suffix - 1) &&
            memchr(tok + off, 0, args[1] - off) == tok + args[1] - 1)
          proc::consume_container(tok + off);
        return Sys::ok();
      }
      if (policy && strcmp(policy, "Sandbox") == 0) return Sys::ok();
      if (policy && strcmp(policy, "Quarantine") == 0) {
        if (call == 87) return Sys::ok();
        if (call == 182) {










          uint64_t args[10] = {};
          if (!copy_in(args, a[2], sizeof args)) return Sys::fail(d::EFAULT_);
          if (args[0] == 0 || args[0] > INT32_MAX) return Sys::fail(d::ESRCH_);
          int32_t pid = static_cast<int32_t>(args[0]);
          proc::Cred cr{};
          if (!proc::cred_of_pid(pid, &cr)) return Sys::fail(d::ESRCH_);
          if (args[2]) {
            int32_t asid = proc::asid_of_pid(pid);
            int32_t tok[8] = {trap::audit_auid_of(asid), static_cast<int32_t>(cr.euid),
                              static_cast<int32_t>(cr.egid), static_cast<int32_t>(cr.ruid),
                              static_cast<int32_t>(cr.rgid), pid, asid, 1};
            if (!copy_out(args[2], tok, sizeof tok)) return Sys::fail(d::EFAULT_);
          }
          if (args[3] && args[4]) {
            uint64_t cap = 0;
            if (!copy_in(&cap, args[3], sizeof cap)) return Sys::fail(d::EFAULT_);
            char path[path::kMax] = {};
            if (proc::path_of(pid, path, sizeof path)) {
              size_t len = strlen(path) + 1;
              if (cap < len) return Sys::fail(d::ERANGE_);
              if (!copy_out(args[4], path, len)) return Sys::fail(d::EFAULT_);
              uint64_t out_len = len;
              if (!copy_out(args[3], &out_len, sizeof out_len)) return Sys::fail(d::EFAULT_);
            } else {
              uint64_t zero = 0;
              if (!copy_out(args[3], &zero, sizeof zero)) return Sys::fail(d::EFAULT_);
            }
          }


          uint64_t zero = 0;
          if (args[6] && args[7] && !copy_out(args[6], &zero, sizeof zero))
            return Sys::fail(d::EFAULT_);
          if (args[8] && args[9] && !copy_out(args[8], &zero, sizeof zero))
            return Sys::fail(d::EFAULT_);
          return Sys::ok();
        }


        if (call == 181) return Sys::ok();
        return Sys::fail(d::ENOATTR_);
      }
      ILOG(kMissing, "__mac_syscall %s %u", policy ? policy : "?", call);
      return Sys::fail(d::ENOSYS_);
    }
    case B_sysctl: return sysctl(c, a);
    case B_sysctlbyname: return sysctlbyname(c, a);
    case B_bsdthread_register: {
      threads::g_reg.thread_start = a[0];
      threads::g_reg.wqthread = a[1];
      threads::g_reg.pthread_size = a[2];
      threads::g_reg.dispatchqueue_offset = a[5];
      if (a[3] && a[4] >= 16 && vm::range_in_guest(a[3], 16)) {
        memcpy(&threads::g_reg.dispatchqueue_offset, gp<uint8_t>(a[3]) + 8, 8);
      }
      set_dispatchqueue_offset(threads::g_reg.dispatchqueue_offset);
      if (a[3] && a[4] >= 56) {
        uint8_t* data = gp<uint8_t>(a[3]);
        memcpy(&threads::g_reg.tsd_offset, data + 24, 4);
        memcpy(&threads::g_reg.mach_thread_self_offset, data + 32, 4);
        const bool app = proc::spawned_as_app();
        uint64_t main_qos = 1u << (8 + (app ? 6 : 4) - 1) | 0xff, hint = 0x16f000000ull;
        memcpy(data + 16, &main_qos, 8);
        if (app) gpu::frame_thread();
        memcpy(data + 40, &hint, 8);
        uint32_t policy = 0x100 | 0;
        memcpy(data + 48, &policy, 4);
      }
      return Sys::ok(0x400000DF);
    }
    case B___channel_open:
    case B___channel_get_info:
    case B___nexus_set_opt:
    case B___nexus_open:
    case B___nexus_register:
    case B___nexus_deregister:
    case B___nexus_create:
    case B___nexus_destroy: {
      if(!bluetooth::enabled() || strcmp(g_exe_path,"/usr/sbin/bluetoothd"))
        return Sys::fail(d::ENOSYS_);
      if(n==B___channel_open) return host(bluetooth::audio_nexus.channel(gp<unsigned char>(a[0]),a[1]));
      if(n==B___channel_get_info) return host(bluetooth::audio_nexus.info(a[0],gp<unsigned char>(a[1]),a[2]));
      if(n==B___nexus_set_opt) return host(bluetooth::audio_nexus.bind(a[0],a[1],gp<unsigned char>(a[2]),a[3]));
      if(n==B___nexus_open) return host(bluetooth::audio_nexus.open(gp<void>(a[0]),a[1]));
      bool create=n==B___nexus_register || n==B___nexus_create;
      if(create && !a[3])return Sys::fail(d::EFAULT_);
      return host(bluetooth::audio_nexus.change(a[0],n==B___nexus_register || n==B___nexus_deregister,
          gp<void>(a[1]),a[2],create?gp<void>(a[3]):nullptr,create?a[4]:0));
    }
    case B_kqueue: return kevent::kqueue_create();
    case B_guarded_kqueue_np: return kevent::kqueue_create();
    case B_kevent: return kevent::kevent(c, 363, a);
    case B_kevent64: return kevent::kevent(c, 369, a);
    case B_kevent_qos: return kevent::kevent(c, 374, a);
    case B_kevent_id: return kevent::kevent(c, 375, a);
    case B_kqueue_workloop_ctl: return kevent::workloop_ctl(a);
    case B_bsdthread_create: return threads::bsdthread_create(c, a);
    case B_bsdthread_terminate: return threads::bsdthread_terminate(c, a);
    case B_workq_open: return Sys::ok();
    case B_workq_kernreturn: return threads::workq_kernreturn(c, a);
    case B_bsdthread_ctl: {
      uint32_t cmd = static_cast<uint32_t>(a[0]);
      uint32_t qos = 0;
      if (cmd == 0x100 && (a[3] & 0x1)) {
        qos = cpu_topo::qos_from_pthread_priority(a[1]);
      }
      if (qos) cpu_topo::apply_qos_cached(qos);
      if (a[0] == 0x800 ) {
        if (a[3] != 0) return Sys::fail(d::EINVAL_);
        int n = cpu_topo::qos_max_parallelism(cpu_topo::info(), a[1], a[2]);
        if (n == -2) return Sys::fail(d::ENOTSUP_);
        return n < 0 ? Sys::fail(d::EINVAL_) : Sys::ok(static_cast<uint64_t>(n));
      }
      return Sys::ok();
    }
    case B___semwait_signal: case B___semwait_signal_nocancel: {
      uint32_t cond = static_cast<uint32_t>(a[0]), mutex = static_cast<uint32_t>(a[1]);
      if (mutex) ipc::semaphore_signal(mutex, false);
      int64_t ns = -1;
      if (a[2]) {
        int64_t sec = static_cast<int64_t>(a[4]), nsec = static_cast<int64_t>(a[5]);
        if (sec < 0) sec = 0;
        if (nsec < 0) nsec = 0;
        if (sec > INT64_MAX / 1000000000ll - 1) ns = INT64_MAX;
        else {
          int64_t s = sec * 1000000000ll;
          ns = nsec > INT64_MAX - s ? INT64_MAX : s + nsec;
        }
      }
      if (cond) {
        uint64_t kr = ipc::semaphore_wait(cond, ns);
        if (kr == 0) return Sys::ok();
        if (kr == 49) return Sys::fail(d::ETIMEDOUT_);
        return Sys::fail(kr == 14 ? d::EINTR_ : d::EINVAL_);
      }
      if (ns > 0) {
        struct timespec ts = {static_cast<time_t>(ns / 1000000000), static_cast<long>(ns % 1000000000)};
        if (nanosleep(&ts, nullptr) < 0 && errno == EINTR) return Sys::fail(d::EINTR_);
      }
      return Sys::fail(d::ETIMEDOUT_);
    }
    case B_gettid: {
      if (!proc::assumed_identity()) return Sys::fail(d::ESRCH_);
      const proc::Cred& cr = proc::cred();
      if (!copy_out(a[0], &cr.ruid, sizeof cr.ruid) || !copy_out(a[1], &cr.rgid, sizeof cr.rgid))
        return Sys::fail(d::EFAULT_);
      return Sys::ok();
    }
    case B_psynch_mutexwait: return psynch_mutexwait(a[0]);
    case B_psynch_mutexdrop: return psynch_mutexdrop(a[0]);
    case B_psynch_cvwait: return psynch_cvwait(a);
    case B_psynch_cvsignal: return psynch_cvsignal(a);
    case B_psynch_cvbroad: return psynch_cvwake(a[0], true);
    case B_psynch_cvclrprepost: return Sys::ok(0);
    case B_psynch_rw_rdlock: return psynch_rw_lock(0, a);
    case B_psynch_rw_wrlock: return psynch_rw_lock(1, a);
    case B_psynch_rw_unlock: return psynch_rw_unlock(a);
    case B_ulock_wait: return do_ulock_wait(static_cast<uint32_t>(a[0]), a[1], a[2], a[3] * 1000);
    case B_ulock_wait2: return do_ulock_wait(static_cast<uint32_t>(a[0]), a[1], a[2], a[3]);
    case B_ulock_wake: return do_ulock_wake(static_cast<uint32_t>(a[0]), a[1]);
    case B_mach_eventlink_signal: return eventlink_result(ipc::eventlink_signal(static_cast<uint32_t>(a[0])), 0);
    case B_mach_eventlink_wait_until: return eventlink_wait_trap(a, false);
    case B_mach_eventlink_signal_wait_until: return eventlink_wait_trap(a, true);
    case B_kdebug_trace64: case B_kdebug_trace: case B_kdebug_trace_string: return Sys::ok();
    case B_kdebug_typefilter: return Sys::fail(d::EINVAL_);
    case B_terminate_with_payload: case B_abort_with_payload: {
      uint64_t str = n == B_abort_with_payload ? a[4] : a[5];
      if (n == B_terminate_with_payload && static_cast<int32_t>(a[0]) != proc::self_pid()) {
        ILOG(kMissing, "terminate_with_payload: pid %d ends pid %d: %s", proc::self_pid(),
             static_cast<int32_t>(a[0]), str ? gstr(str) : "");
        const uint64_t k[3] = {a[0], 9, 0};
        return proc::kill(c, k);
      }
      logf("ikernel: %s (pid %d %s) namespace %llu code %#llx: %s", bsd_name(n), proc::self_pid(), g_exe_path,
           (unsigned long long)a[n == B_abort_with_payload ? 0 : 1],
           (unsigned long long)a[n == B_abort_with_payload ? 1 : 2], str ? gstr(str) : "");
      log_guest_frames(c.x()[29]);
      log_crash_messages();
      proc::on_exit(6);
      _exit(134);
    }
    case B_openbyid_np: {
      if (!vm::range_in_guest(a[0], 8) || !vm::range_in_guest(a[1], 8)) return Sys::fail(d::EFAULT_);
      int32_t fsid;
      uint64_t ino;
      memcpy(&fsid, gp<uint8_t>(a[0]), 4);
      memcpy(&ino, gp<uint8_t>(a[1]), 8);
      int dflags = static_cast<int>(a[2]);
      dflags &= ~d::O_EVTONLY_;

      const int lflags = d::open_flags_to_linux(dflags);









      const int destructive = lflags & (O_TRUNC | O_APPEND);
      auto try_open = [&](const char* guest, int* err_out, bool* stale_out) -> int {
        *stale_out = false;
        char host[path::kMax];
        if (int e = path::resolve(guest, true, host)) {
          *err_out = e;
          *stale_out = (e == d::ENOENT_ || e == d::ENOTDIR_);
          return -1;
        }
        auto path_stale = [&]() {
          struct stat st;
          int rc = (lflags & O_NOFOLLOW) ? lstat(host, &st) : stat(host, &st);
          if (rc != 0) return errno == ENOENT || errno == ENOTDIR;
          return static_cast<uint64_t>(st.st_ino) != ino || volume_dev(host) != fsid;
        };
        if (((lflags & O_ACCMODE) != O_RDONLY || (lflags & (O_CREAT | O_TRUNC | O_APPEND))) &&
            d::is_macos_sealed_host_path(host)) {
          *err_out = d::EROFS_;
          *stale_out = path_stale();
          return -1;
        }
        int fd = open(host, (lflags & ~(O_CREAT | O_TRUNC)) | O_CLOEXEC, 0);
        if (fd < 0) {
          const int e = errno;
          *err_out = d::err(e);
          *stale_out = (e == ENOENT || e == ENOTDIR) || path_stale();
          return -1;
        }





        struct stat got;
        if (fstat(fd, &got) != 0 || static_cast<uint64_t>(got.st_ino) != ino ||
            volume_dev(host) != fsid) {
          close(fd);
          *err_out = d::ENOENT_;
          *stale_out = true;
          return -1;
        }
        return fd;
      };
      char guest[path::kMax], local[path::kMax];
      int fd = -1;
      int err = d::ENOENT_;
      bool stale = true;
      if (lookup_inode_path(fsid, ino, guest, sizeof guest)) {
        fd = try_open(guest, &err, &stale);
        if (fd < 0 && stale && lookup_local_inode_path(fsid, ino, local, sizeof local) &&
            strcmp(local, guest) != 0) {
          fd = try_open(local, &err, &stale);
        }
      }
      if (fd < 0 && stale) {
        if (find_inode_path(fsid, ino, guest, sizeof guest)) {
          fd = try_open(guest, &err, &stale);
        } else {
          ILOG(kMissing, "openbyid_np dev %#x ino %llu: not seen", fsid, (unsigned long long)ino);
          err = d::ENOENT_;
        }
      }
      if (fd < 0) return Sys::fail(err);
      if ((destructive & O_TRUNC) && ftruncate(fd, 0) != 0) {
        const int e2 = errno;
        close(fd);
        return Sys::fail(d::err(e2));
      }
      if (destructive & O_APPEND) fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_APPEND);
      return Sys::ok(static_cast<uint64_t>(fd));
    }
    case B_fsgetpath:
    case B_fsgetpath_ext: {
      uint32_t fsid[2];
      memcpy(fsid, gp<uint8_t>(a[2]), 8);
      const int32_t dev = static_cast<int32_t>(fsid[0]);
      auto matches_live = [&](const char* candidate) {
        char hp[path::kMax];
        struct stat st;
        return path::resolve(candidate, false, hp) == 0 && lstat(hp, &st) == 0 &&
               volume_dev(hp) == dev && static_cast<uint64_t>(st.st_ino) == a[3];
      };
      char cached[path::kMax], local[path::kMax];
      const char* known = loader::known_path(fsid[0], a[3]);
      if (!known && lookup_inode_path(dev, a[3], cached, sizeof cached)) {
        if (matches_live(cached)) {
          known = cached;
        } else if (lookup_local_inode_path(dev, a[3], local, sizeof local) &&
                   strcmp(local, cached) != 0 && matches_live(local)) {
          known = local;
        }
      }
      char walked[path::kMax];
      if (!known && find_inode_path(static_cast<int32_t>(fsid[0]), a[3], walked, sizeof walked)) {
        known = walked;
      }
      if (!known && a[3] == 2) known = mount_point(static_cast<int32_t>(fsid[0]));
      if (!known) {
        ILOG(kMissing, "fsgetpath dev %#x ino %llu", fsid[0], (unsigned long long)a[3]);
        return Sys::fail(d::ENOENT_);
      }
      size_t len = strlen(known) + 1;
      if (len > a[1]) return Sys::fail(d::ENOSPC_);
      memcpy(gp<char>(a[0]), known, len);
      return Sys::ok(len);
    }
    case B_crossarch_trap: return Sys::fail(d::ENOTSUP_);
    case B_fsctl: case B_ffsctl: {
      uint32_t req = static_cast<uint32_t>(a[1]);
      uint32_t len = (req >> 16) & 0x1FFF;
      ILOG(kMissing, "%s request %#x ('%c' %u, %u bytes): zeroes", bsd_name(n), req,
           static_cast<char>((req >> 8) & 0xFF), req & 0xFF, len);
      if ((req & 0x40000000u) && a[2] && len) memset(gp<uint8_t>(a[2]), 0, len);
      return Sys::ok();
    }
    case B_proc_info: return proc_info(c, a);
    case B_proc_info_extended_id: return proc_info_extended_id(c, a);
    default: {
      Sys r;
      if (net_call(n, a, &r)) {
        switch (n) {
          case B_sendto: case B_sendto_nocancel:
            return transfer(a[0], true, r, a[4], a[5]);
          case B_sendmsg: case B_sendmsg_nocancel:
            return transfer(a[0], true, r);
          case B_recvfrom: case B_recvfrom_nocancel: {
            if (a[3] & 2) return r;
            uint64_t plen = (a[4] && a[5] && vm::range_in_guest(a[5], 4)) ? *gp<uint32_t>(a[5]) : 0;
            return transfer(a[0], false, r, a[4], plen);
          }
          case B_recvmsg: case B_recvmsg_nocancel:
            return (a[2] & 2) ? r : transfer(a[0], false, r);
          default: return r;
        }
      }
      if (fs_call(c, n, a, &r)) return r;
      if (misc_call(c, n, a, &r)) return r;
      static constexpr bsd_aio::Ops kAioOps{
          copy_in,
          vm::range_in_guest,
          memobj::prepare_write,
          [](int dsig) {
            int lsig = proc::darwin_signal_to_linux(dsig);
            if (lsig <= 0) return;
            if (!guest_signal_is_caught(dsig)) {
              ILOG(kMissing, "aio signal %d: guest signal has no handler", dsig);
              return;
            }
            ::kill(getpid(), lsig);
          },
          kLogFd,
      };
      if (bsd_aio::call(n, a, &r, kAioOps)) return r;
      ILOG(kMissing, "bsd %s (%d)", bsd_name(n), n);
      return Sys::fail(d::ENOSYS_);
    }
  }
}

}
