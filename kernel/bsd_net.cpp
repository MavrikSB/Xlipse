// SPDX-License-Identifier: GPL-3.0-or-later

#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <linux/tcp.h>
#include <net/if.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <climits>
#include <cstdio>
#include <poll.h>
#include <cstring>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "accessory_route.h"
#include "commpage.h"
#include "darwin.h"
#include "gen/trap_names.inc"
#include "identity.h"
#include "kevent.h"
#include "log.h"
#include "proc.h"
#include "torch.h"
#include "wifi.h"
#include "memobj.h"
#include "network_link.h"
#include "tcp_info.h"
#include "path.h"
#include "shm.h"
#include "trap.h"
#include "vm.h"

namespace idroid { extern char g_exe_path[1024]; }

namespace idroid::trap {
bool net_lo_reconnect(int fd);
bool net_ctl_fd(int fd);
Sys net_ctl_write(int fd, const void* buf, size_t len);
namespace {
using namespace idroid::gen;
namespace d = idroid::darwin;

template <typename T>
T* gp(uint64_t addr) { return reinterpret_cast<T*>(addr); }
Sys host(long r) { return r < 0 ? Sys::fail(d::err(errno)) : Sys::ok(static_cast<uint64_t>(r)); }

constexpr uint32_t kInterfaceIndex = 4;
constexpr int kIpOutIf = 0x25e0;

std::atomic<bool> g_has_routes{false};

Sys open_route_socket(int type) {
  if (type != SOCK_RAW) return Sys::fail(d::err(EPROTOTYPE));
  int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
  if (fd < 0) return host(fd);
  sockaddr_un name{};
  name.sun_family = AF_UNIX;
  sockaddr* addr = reinterpret_cast<sockaddr*>(&name);
  socklen_t len = sizeof name;
  if (bind(fd, addr, offsetof(sockaddr_un, sun_path)) || getsockname(fd, addr, &len) || connect(fd, addr, len)) {
    int e = errno;
    close(fd);
    return Sys::fail(d::err(e));
  }
  g_has_routes = true;
  return Sys::ok(fd);
}




constexpr int kInertBits = 65536;
constexpr uint32_t kNstatCtlId = 2;
std::atomic<uint64_t> g_inert_ctl[kInertBits / 64];

struct NstatWatch {
  uint32_t provider = 0;
  uint64_t filter = 0;
  int32_t target_pid = 0;
};

struct CtlSocket {
  int fd = -1;
  int peer = -1;
  uint32_t ctl_id = 0;
  std::vector<NstatWatch> watches;
  std::vector<uint64_t> announced;
  std::vector<uint64_t> removed;
};

std::mutex g_ctl_lock;
std::vector<CtlSocket> g_ctl_sockets;
std::atomic<bool> g_has_nstat{false};

std::atomic<int> wifi_peer[kInertBits]{};

void set_inert_ctl(int fd, bool v) {
  if (fd < 0 || fd >= kInertBits) return;
  uint64_t bit = 1ull << (fd & 63);
  if (v) g_inert_ctl[fd >> 6].fetch_or(bit, std::memory_order_relaxed);
  else g_inert_ctl[fd >> 6].fetch_and(~bit, std::memory_order_relaxed);
}

bool is_inert_ctl(int fd) {
  return fd >= 0 && fd < kInertBits &&
         (g_inert_ctl[fd >> 6].load(std::memory_order_relaxed) & (1ull << (fd & 63))) != 0;
}

void ctl_register(int fd, int peer) {
  std::lock_guard<std::mutex> lock(g_ctl_lock);
  for (auto& s : g_ctl_sockets) {
    if (s.fd == fd) {
      if (s.peer >= 0 && s.peer != peer) close(s.peer);
      s = CtlSocket{fd, peer, 0, {}, {}, {}};
      return;
    }
  }
  g_ctl_sockets.push_back(CtlSocket{fd, peer, 0, {}, {}, {}});
}

void ctl_connect(int fd, uint32_t ctl_id) {
  std::lock_guard<std::mutex> lock(g_ctl_lock);
  for (auto& s : g_ctl_sockets) {
    if (s.fd == fd) {
      s.ctl_id = ctl_id;
      if (ctl_id == kNstatCtlId) {
        int buf = 512 * 1024;
        setsockopt(s.fd, SOL_SOCKET, SO_RCVBUF, &buf, sizeof buf);
        setsockopt(s.peer, SOL_SOCKET, SO_SNDBUF, &buf, sizeof buf);
        g_has_nstat.store(true, std::memory_order_release);
      }
      return;
    }
  }
}

void ctl_close(int fd) {
  std::lock_guard<std::mutex> lock(g_ctl_lock);
  for (size_t i = 0; i < g_ctl_sockets.size(); ++i) {
    if (g_ctl_sockets[i].fd == fd) {
      if (g_ctl_sockets[i].peer >= 0) close(g_ctl_sockets[i].peer);
      g_ctl_sockets.erase(g_ctl_sockets.begin() + i);
      break;
    }
  }
  bool any = false;
  for (const auto& s : g_ctl_sockets)
    if (s.ctl_id == kNstatCtlId) { any = true; break; }
  g_has_nstat.store(any, std::memory_order_release);
}

namespace ntstat {

struct Hdr {
  uint64_t context;
  uint32_t type;
  uint16_t length;
  uint16_t flags;
};
static_assert(sizeof(Hdr) == 16);

struct Counts {
  uint64_t rxpackets, rxbytes, txpackets, txbytes;
  uint64_t cell_rxbytes, cell_txbytes, wifi_rxbytes, wifi_txbytes, wired_rxbytes, wired_txbytes;
  uint32_t rxdup, rxooo, txretrans, conn_att, conn_succ, min_rtt, avg_rtt, var_rtt;
};
static_assert(sizeof(Counts) == 112);

struct ActivityBitmap {
  uint64_t start;
  uint64_t bitmap[2];
};
static_assert(sizeof(ActivityBitmap) == 24);

struct TrafficStats {
  uint64_t rxpackets, rxbytes, txpackets, txbytes;
  ActivityBitmap bitmap;
};
static_assert(sizeof(TrafficStats) == 56);

struct DetailedCounts {
  TrafficStats media[7];
  uint64_t rxdup, rxooo, txretrans;
  uint32_t min_rtt, avg_rtt, var_rtt, xtra_flags;
  uint8_t xtra_uuid[16];
};
static_assert(sizeof(DetailedCounts) == 448);

struct TcpDesc {
  uint64_t upid, eupid, start_timestamp, timestamp, rx_transfer_size, tx_transfer_size;
  ActivityBitmap activity_bitmap;
  uint32_t ifindex, state;
  uint32_t sndbufsize, sndbufused, rcvbufsize, rcvbufused;
  uint32_t txunacked, txwindow, txcwindow, traffic_class, traffic_mgt_flags;
  uint32_t pid, epid;
  uint8_t local[28];
  uint8_t remote[28];
  char cc_algo[16];
  char pname[64];
  uint8_t uuid[16], euuid[16], vuuid[16], fuuid[16];
  uint32_t persona_id, uid, connstatus, ifnet_properties;
  uint8_t fallback_mode, reserved[3];
  uint8_t tail_pad[32];
};
static_assert(sizeof(TcpDesc) == 376);

struct UdpDesc {
  uint64_t upid, eupid, start_timestamp, timestamp;
  ActivityBitmap activity_bitmap;
  uint8_t local[28];
  uint8_t remote[28];
  uint32_t ifindex;
  uint32_t rcvbufsize, rcvbufused, traffic_class;
  uint32_t pid;
  char pname[64];
  uint32_t epid;
  uint8_t uuid[16], euuid[16], vuuid[16], fuuid[16];
  uint32_t persona_id, uid, ifnet_properties;
  uint8_t fallback_mode, reserved[3];
};
static_assert(sizeof(UdpDesc) == 280);

struct MsgAdded {
  Hdr hdr;
  uint64_t srcref;
  uint32_t provider;
  uint8_t reserved[4];
};
static_assert(sizeof(MsgAdded) == 32);

struct MsgRemoved {
  Hdr hdr;
  uint64_t srcref;
};
static_assert(sizeof(MsgRemoved) == 24);

struct MsgCounts {
  Hdr hdr;
  uint64_t srcref;
  uint64_t event_flags;
  Counts counts;
};
static_assert(sizeof(MsgCounts) == 144);

struct MsgDescHdr {
  Hdr hdr;
  uint64_t srcref;
  uint64_t event_flags;
  uint32_t provider;
  uint8_t reserved[4];
};
static_assert(sizeof(MsgDescHdr) == 40);

struct MsgUpdateHdr {
  Hdr hdr;
  uint64_t srcref;
  uint64_t event_flags;
  Counts counts;
  uint32_t provider;
  uint8_t reserved[4];
};
static_assert(sizeof(MsgUpdateHdr) == 152);

struct MsgDetailsHdr {
  Hdr hdr;
  uint64_t srcref;
  uint64_t event_flags;
  DetailedCounts counts;
  uint32_t provider;
  uint8_t reserved[4];
};
static_assert(sizeof(MsgDetailsHdr) == 488);

constexpr uint32_t kWifiNonLocal = 0x00000008u | 0x00001000u | 0x00010000u;
constexpr uint64_t kSrcRefAll = ~0ull;

uint64_t make_srcref(uint32_t provider, int32_t pid) {
  return (static_cast<uint64_t>(provider) << 32) | static_cast<uint32_t>(pid);
}

void send_pkt(int peer, const void* data, size_t len) {
  if (peer >= 0 && len > 0) send(peer, data, len, MSG_DONTWAIT | MSG_NOSIGNAL);
}

void send_success(int peer, uint64_t ctx) {
  Hdr h{ctx, 0 , sizeof(Hdr), 0};
  send_pkt(peer, &h, sizeof h);
}

void fill_counts(Counts& c, uint64_t rxb, uint64_t txb, uint64_t rxp, uint64_t txp) {
  c = {};
  c.rxpackets = rxp;
  c.rxbytes = rxb;
  c.txpackets = txp;
  c.txbytes = txb;
  c.wifi_rxbytes = rxb;
  c.wifi_txbytes = txb;
}

void fill_detailed(DetailedCounts& d, uint64_t rxb, uint64_t txb, uint64_t rxp, uint64_t txp) {
  d = {};
  auto set = [&](TrafficStats& ts) {
    ts.rxpackets = rxp;
    ts.rxbytes = rxb;
    ts.txpackets = txp;
    ts.txbytes = txb;
  };
  set(d.media[0]);
  set(d.media[2]);
}

void fill_sockaddr_in(uint8_t (&dst)[28], uint32_t ip_be, uint16_t port_be) {
  memset(dst, 0, sizeof dst);
  dst[0] = 16;
  dst[1] = 2;
  memcpy(dst + 2, &port_be, 2);
  memcpy(dst + 4, &ip_be, 4);
}

void fill_tcp_desc(TcpDesc& d, const proc::NetSnapshot& s) {
  d = {};
  uint64_t now = commpage::absolute_time();
  d.upid = static_cast<uint64_t>(s.pid);
  d.eupid = d.upid;
  d.start_timestamp = proc::start_abstime_of(s.pid);
  d.timestamp = now;
  d.ifindex = kInterfaceIndex;
  d.state = 0;
  d.pid = static_cast<uint32_t>(s.pid);
  d.epid = d.pid;
  fill_sockaddr_in(d.local, 0, 0);
  fill_sockaddr_in(d.remote, 0, 0);
  snprintf(d.pname, sizeof d.pname, "%s", s.comm);
  d.uid = s.uid;
  d.ifnet_properties = kWifiNonLocal;
}

void fill_udp_desc(UdpDesc& d, const proc::NetSnapshot& s) {
  d = {};
  uint64_t now = commpage::absolute_time();
  d.upid = static_cast<uint64_t>(s.pid);
  d.eupid = d.upid;
  d.start_timestamp = proc::start_abstime_of(s.pid);
  d.timestamp = now;
  fill_sockaddr_in(d.local, 0, 0);
  fill_sockaddr_in(d.remote, 0, 0);
  d.ifindex = kInterfaceIndex;
  d.pid = static_cast<uint32_t>(s.pid);
  snprintf(d.pname, sizeof d.pname, "%s", s.comm);
  d.epid = d.pid;
  d.uid = s.uid;
  d.ifnet_properties = kWifiNonLocal;
}

bool is_announced(const CtlSocket& s, uint64_t ref) {
  return std::find(s.announced.begin(), s.announced.end(), ref) != s.announced.end();
}

bool is_removed(const CtlSocket& s, uint64_t ref) {
  return std::find(s.removed.begin(), s.removed.end(), ref) != s.removed.end();
}

void ensure_announced(CtlSocket& s, uint32_t provider, uint64_t filter, uint64_t ref) {
  if (is_announced(s, ref)) return;
  s.announced.push_back(ref);
  if (filter & 0x0000000000100000ull ) return;
  MsgAdded msg{};
  msg.hdr = {0, 10001 , sizeof msg, 0};
  msg.srcref = ref;
  msg.provider = provider;
  send_pkt(s.peer, &msg, sizeof msg);
}

void emit_source(int peer, uint32_t reply_type, uint64_t ctx, uint32_t provider,
                 const proc::NetSnapshot& sn) {
  bool tcp = (provider == 2);
  uint64_t rxb = tcp ? sn.tcp_rx_bytes : sn.udp_rx_bytes;
  uint64_t txb = tcp ? sn.tcp_tx_bytes : sn.udp_tx_bytes;
  uint64_t rxp = tcp ? sn.tcp_rx_packets : sn.udp_rx_packets;
  uint64_t txp = tcp ? sn.tcp_tx_packets : sn.udp_tx_packets;
  uint64_t ref = make_srcref(provider, sn.pid);

  if (reply_type == 10004 ) {
    MsgCounts msg{};
    msg.hdr = {ctx, 10004, sizeof msg, 0};
    msg.srcref = ref;
    fill_counts(msg.counts, rxb, txb, rxp, txp);
    send_pkt(peer, &msg, sizeof msg);
    return;
  }
  uint8_t buf[sizeof(MsgDetailsHdr) + sizeof(TcpDesc)] = {};
  size_t hsz = 0;
  if (reply_type == 10003 ) {
    MsgDescHdr h{};
    h.srcref = ref;
    h.provider = provider;
    hsz = sizeof h;
    memcpy(buf, &h, hsz);
  } else if (reply_type == 10006 ) {
    MsgUpdateHdr h{};
    h.srcref = ref;
    h.provider = provider;
    fill_counts(h.counts, rxb, txb, rxp, txp);
    hsz = sizeof h;
    memcpy(buf, &h, hsz);
  } else if (reply_type == 10008 ) {
    MsgDetailsHdr h{};
    h.srcref = ref;
    h.provider = provider;
    fill_detailed(h.counts, rxb, txb, rxp, txp);
    hsz = sizeof h;
    memcpy(buf, &h, hsz);
  } else {
    return;
  }
  size_t dsz = tcp ? sizeof(TcpDesc) : sizeof(UdpDesc);
  if (tcp) {
    TcpDesc td{};
    fill_tcp_desc(td, sn);
    memcpy(buf + hsz, &td, dsz);
  } else {
    UdpDesc ud{};
    fill_udp_desc(ud, sn);
    memcpy(buf + hsz, &ud, dsz);
  }
  Hdr hdr{ctx, reply_type, static_cast<uint16_t>(hsz + dsz), 0};
  memcpy(buf, &hdr, sizeof hdr);
  send_pkt(peer, buf, hsz + dsz);
}

void handle_message(CtlSocket& s, const uint8_t* data, size_t len) {
  if (len < sizeof(Hdr)) return;
  Hdr hdr{};
  memcpy(&hdr, data, sizeof hdr);
  const bool self_only = identity::ios() && proc::cred().euid != 0;
  const int32_t self_pid = proc::self_pid();

  auto snapshot_all = [&]() {
    std::vector<proc::NetSnapshot> snaps(proc::kMaxProcs);
    int n = proc::snapshot_net(snaps.data(), proc::kMaxProcs);
    snaps.resize(n);
    return snaps;
  };

  auto matches = [&](const NstatWatch& w, const proc::NetSnapshot& sn) {
    if (self_only && sn.pid != self_pid) return false;
    if (w.target_pid > 0 && sn.pid != w.target_pid) return false;
    if (is_removed(s, make_srcref(w.provider, sn.pid))) return false;
    if (w.provider == 2) return (sn.tcp_rx_bytes | sn.tcp_tx_bytes) != 0;
    if (w.provider == 4) return (sn.udp_rx_bytes | sn.udp_tx_bytes) != 0;
    return false;
  };

  switch (hdr.type) {
    case 1002: {
      if (len < 36) break;
      uint64_t filter = 0;
      uint32_t provider = 0;
      int32_t target_pid = 0;
      memcpy(&filter, data + 16, 8);
      memcpy(&provider, data + 32, 4);
      if (len >= 40) memcpy(&target_pid, data + 36, 4);
      if (provider == 2 || provider == 4) {
        std::erase_if(s.removed, [provider](uint64_t ref) { return (ref >> 32) == provider; });
        bool dup = false;
        for (auto& w : s.watches) {
          if (w.provider == provider) {
            w.filter = filter;
            w.target_pid = target_pid;
            dup = true;
            break;
          }
        }
        if (!dup) s.watches.push_back(NstatWatch{provider, filter, target_pid});
        auto snaps = snapshot_all();
        for (const auto& sn : snaps) {
          if (!matches(NstatWatch{provider, filter, target_pid}, sn)) continue;
          uint64_t ref = make_srcref(provider, sn.pid);
          ensure_announced(s, provider, filter, ref);
        }
      }
      if (hdr.context) send_success(s.peer, hdr.context);
      break;
    }
    case 1003: {
      if (len >= 24) {
        uint64_t ref = 0;
        memcpy(&ref, data + 16, 8);
        std::erase(s.announced, ref);
        if (!is_removed(s, ref)) s.removed.push_back(ref);
        MsgRemoved rem{{0, 10002, sizeof rem, 0}, ref};
        send_pkt(s.peer, &rem, sizeof rem);
      }
      if (hdr.context) send_success(s.peer, hdr.context);
      break;
    }
    case 1004:
    case 1005:
    case 1007:
    case 1009: {
      if (len < 24) break;
      uint64_t srcref = 0;
      memcpy(&srcref, data + 16, 8);
      uint32_t rtype = hdr.type == 1004 ? 10004 : hdr.type == 1005 ? 10003 : hdr.type == 1007 ? 10006 : 10008;
      auto snaps = snapshot_all();
      if (srcref == kSrcRefAll) {
        for (const auto& w : s.watches) {
          for (const auto& sn : snaps) {
            if (!matches(w, sn)) continue;
            uint64_t ref = make_srcref(w.provider, sn.pid);
            ensure_announced(s, w.provider, w.filter, ref);
            emit_source(s.peer, rtype, 0, w.provider, sn);
          }
        }
        if (hdr.context) send_success(s.peer, hdr.context);
      } else {
        uint32_t prov = static_cast<uint32_t>(srcref >> 32);
        int32_t pid = static_cast<int32_t>(srcref & 0xffffffffu);
        bool sent_one = false;
        if ((!self_only || pid == self_pid) && !is_removed(s, srcref)) {
          for (const auto& sn : snaps) {
            if (sn.pid == pid && (prov == 2 || prov == 4)) {
              emit_source(s.peer, rtype, hdr.context, prov, sn);
              sent_one = true;
              break;
            }
          }
        }
        if (!sent_one && hdr.context) send_success(s.peer, hdr.context);
      }
      break;
    }
    case 1008: {
      if (hdr.context) send_success(s.peer, hdr.context);
      break;
    }
    default:
      if (hdr.context) send_success(s.peer, hdr.context);
      break;
  }
}

}
}

bool local_dgram(int fd) {
  int v = 0;
  socklen_t n = sizeof v;
  if (getsockopt(fd, SOL_SOCKET, SO_TYPE, &v, &n) != 0 || v != SOCK_DGRAM) return false;
  n = sizeof v;
  return getsockopt(fd, SOL_SOCKET, SO_DOMAIN, &v, &n) == 0 && v == AF_UNIX;
}

namespace {

Sys sent(bool dgram, long r) {
  if (r < 0 && errno == EAGAIN && dgram) return Sys::fail(d::err(ENOBUFS));
  return host(r);
}

bool fill_random(uint8_t* dst, size_t n) {
  uint8_t tmp[16];
  if (n > sizeof tmp) return false;
  size_t got = 0;
  while (got < n) {
    ssize_t r = getrandom(tmp + got, n - got, 0);
    if (r < 0) {
      if (errno == EINTR) continue;
      return false;
    }
    got += static_cast<size_t>(r);
  }
  memcpy(dst, tmp, n);
  return true;
}

constexpr uint32_t kDarwinUnixPath = 104;
constexpr uint32_t kDarwinUnixSize = 2 + kDarwinUnixPath;
constexpr uint32_t kAddressMax = kDarwinUnixSize;

constexpr char kLoPrefix[] = "/udp";
constexpr uint32_t kLoPrivileged = 1024;
constexpr uint32_t kLoopback = 0x7f000001;

struct LoDir {
  int fd = -1;
  ~LoDir() { if (fd >= 0) close(fd); }
};

bool lo_name(uint32_t port, sockaddr_un* un, socklen_t* len, LoDir& dir) {
  un->sun_family = AF_UNIX;
  int n;
  if (strlen(path::shm_dir()) + sizeof kLoPrefix + 5 <= sizeof un->sun_path) {
    n = snprintf(un->sun_path, sizeof un->sun_path, "%s%s%u", path::shm_dir(), kLoPrefix, port);
  } else {
    if (dir.fd < 0) dir.fd = open(path::shm_dir(), O_PATH | O_DIRECTORY | O_CLOEXEC);
    if (dir.fd < 0) return false;
    n = snprintf(un->sun_path, sizeof un->sun_path, "/proc/self/fd/%d/.%s%u", dir.fd, kLoPrefix, port);
  }
  if (n < 0 || static_cast<size_t>(n) >= sizeof un->sun_path) { errno = ENAMETOOLONG; return false; }
  *len = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + n + 1);
  return true;
}

int lo_port(const char* name, size_t room) {
  std::string_view p(name, strnlen(name, room));
  std::string_view dir(path::shm_dir()), prefix(kLoPrefix);
  if (p.starts_with(dir)) {
    p.remove_prefix(dir.size());
  } else {
    constexpr std::string_view fds = "/proc/self/fd/";
    if (!p.starts_with(fds)) return -1;
    p.remove_prefix(fds.size());
    size_t digits = p.find_first_not_of("0123456789");
    if (!digits || digits == p.npos || p.substr(digits, 2) != "/.") return -1;
    p.remove_prefix(digits + 2);
  }
  if (!p.starts_with(prefix) || p.size() == prefix.size()) return -1;
  p.remove_prefix(prefix.size());
  uint32_t port = 0;
  for (char c : p) {
    if (c < '0' || c > '9' || (port = port * 10 + (c - '0')) > 65535) return -1;
  }
  return static_cast<int>(port);
}

int lo_bound_port(int fd) {
  sockaddr_un un{};
  socklen_t len = sizeof un;
  if (getsockname(fd, reinterpret_cast<sockaddr*>(&un), &len) != 0 || un.sun_family != AF_UNIX) return -1;
  return lo_port(un.sun_path, len > offsetof(sockaddr_un, sun_path) ? len - offsetof(sockaddr_un, sun_path) : 0);
}

bool inet_udp(int fd) {
  int v = 0;
  socklen_t n = sizeof v;
  if (getsockopt(fd, SOL_SOCKET, SO_DOMAIN, &v, &n) != 0 || v != AF_INET) return false;
  n = sizeof v;
  return getsockopt(fd, SOL_SOCKET, SO_TYPE, &v, &n) == 0 && v == SOCK_DGRAM;
}

bool lo_stale(const sockaddr_un& un, socklen_t len) {
  int probe = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  bool stale = probe >= 0 && connect(probe, reinterpret_cast<const sockaddr*>(&un), len) != 0 &&
               errno == ECONNREFUSED;
  if (probe >= 0) close(probe);
  return stale;
}

std::atomic<uint16_t> g_lo_peers[65536]{};
std::atomic<bool> g_has_loopback{false};

int lo_convert(int fd, uint32_t port) {
  if (mkdir(path::shm_dir(), 0777) != 0 && errno != EEXIST) return d::err(errno);
  int s = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  if (s < 0) return d::err(errno);
  for (int opt : {SO_RCVTIMEO, SO_SNDTIMEO}) {
    timeval limit{};
    socklen_t n = sizeof limit;
    if (getsockopt(fd, SOL_SOCKET, opt, &limit, &n) == 0) setsockopt(s, SOL_SOCKET, opt, &limit, n);
  }
  LoDir dir;
  sockaddr_un un{};
  socklen_t len = 0;
  uint32_t bound = 0;
  int error = EADDRINUSE;
  for (int attempt = 0; attempt < 64 && !bound; ++attempt) {
    uint32_t p = port;
    if (!p) {
      uint16_t r = 0;
      if (getrandom(&r, sizeof r, 0) != sizeof r) r = static_cast<uint16_t>(attempt * 977);
      p = 49152 + r % 16384;
    }
    if (!lo_name(p, &un, &len, dir)) { error = errno; break; }
    if (bind(s, reinterpret_cast<sockaddr*>(&un), len) == 0) { bound = p; break; }
    if ((error = errno) != EADDRINUSE) break;
    if (lo_stale(un, len) && unlink(un.sun_path) == 0 && bind(s, reinterpret_cast<sockaddr*>(&un), len) == 0) {
      bound = p;
      break;
    }
    if (port) break;
  }
  if (!bound) {
    close(s);
    return d::err(error);
  }
  std::vector<int> aliases;
  struct stat old{};
  if (fstat(fd, &old) != 0) {
    int e = errno;
    unlink(un.sun_path);
    close(s);
    return d::err(e);
  }
  {
    if (DIR* dir = opendir("/proc/self/fd")) {
      while (dirent* e = readdir(dir)) {
        int other = atoi(e->d_name);
        struct stat st{};
        if (e->d_name[0] == '.' || other == fd || other == dirfd(dir) || other == s) continue;
        if (fstat(other, &st) == 0 && st.st_ino == old.st_ino && st.st_dev == old.st_dev) aliases.push_back(other);
      }
      closedir(dir);
    }
  }
  int status = fcntl(fd, F_GETFL);
  if (status < 0 || ((status & O_NONBLOCK) && fcntl(s, F_SETFL, O_NONBLOCK) < 0)) {
    int e = errno;
    unlink(un.sun_path);
    close(s);
    return d::err(e);
  }
  g_lo_peers[bound] = 0;
  g_has_loopback = true;
  aliases.insert(aliases.begin(), fd);
  for (size_t i = 0; i < aliases.size(); ++i) {
    int flags = fcntl(aliases[i], F_GETFD);
    struct stat current{};
    bool same = flags >= 0 && !fstat(aliases[i], &current) &&
                current.st_dev == old.st_dev && current.st_ino == old.st_ino;
    if (!same || dup3(s, aliases[i], (flags & FD_CLOEXEC) ? O_CLOEXEC : 0) < 0) {
      if (i) continue;
      int e = same ? errno : EBADF;
      unlink(un.sun_path);
      close(s);
      return d::err(e);
    }
    kevent::fd_replaced(aliases[i]);
  }
  close(s);
  return 0;
}

struct Address {
  sockaddr_storage storage{};
  socklen_t len = sizeof storage;
  int dir = -1;

  LoDir lo_dir;
  Address() = default;
  Address(const Address&) = delete;
  Address& operator=(const Address&) = delete;
  ~Address() {
    if (dir >= 0) close(dir);
  }

  sockaddr* ptr() { return reinterpret_cast<sockaddr*>(&storage); }

  int read(uint64_t addr, uint32_t size, bool for_bind = false) {
    if (size < 2) return d::EINVAL_;
    if (!vm::range_in_guest(addr, size)) return d::EFAULT_;
    auto* src = gp<uint8_t>(addr);
    if (src[1] == 1) return read_local(reinterpret_cast<const char*>(src + 2), size - 2, for_bind);
    int family = src[1] == 2 ? AF_INET : src[1] == 30 ? AF_INET6 : AF_UNSPEC;
    if (!family) return d::EAFNOSUPPORT_;
    len = family == AF_INET ? sizeof(sockaddr_in) : sizeof(sockaddr_in6);
    if (size < len) return d::EINVAL_;
    memcpy(&storage, src, len);
    storage.ss_family = family;
    if (family == AF_INET6) {
      auto& scope = reinterpret_cast<sockaddr_in6&>(storage).sin6_scope_id;
      if (scope) {
        scope = net_host_index(scope);
        if (!scope) return d::ENXIO_;
      }
    }
    return 0;
  }

  int read_local(const char* guest, uint32_t room, bool for_bind) {
    auto& un = reinterpret_cast<sockaddr_un&>(storage);
    un.sun_family = AF_UNIX;
    room = std::min(room, kDarwinUnixPath);
    size_t n = strnlen(guest, room);
    if (n == 0) {
      len = offsetof(sockaddr_un, sun_path);
      return 0;
    }
    char name[kDarwinUnixPath + 1];
    memcpy(name, guest, n);
    name[n] = 0;
    char ignored[path::kMax], resolved[path::kMax];
    if (int e = path::resolve(name, !for_bind, ignored, resolved)) return e;
    std::string host(path::root(), path::root_len());
    host += resolved;
    if (host.size() < sizeof un.sun_path) {
      memcpy(un.sun_path, host.c_str(), host.size() + 1);
      len = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + host.size() + 1);
      return 0;
    }
    size_t slash = host.rfind('/');
    std::string parent = host.substr(0, slash ? slash : 1);
    dir = open(parent.c_str(), O_PATH | O_DIRECTORY | O_CLOEXEC);
    if (dir < 0) return d::err(errno);
    int m = snprintf(un.sun_path, sizeof un.sun_path, "/proc/self/fd/%d/%s", dir,
                     host.c_str() + slash + 1);
    if (m < 0 || static_cast<size_t>(m) >= sizeof un.sun_path) return d::ENAMETOOLONG_;
    len = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + m + 1);
    return 0;
  }

  void write(void* dst, uint32_t* size) {
    if (storage.ss_family == AF_UNIX) {
      const auto& un = reinterpret_cast<const sockaddr_un&>(storage);
      int port = lo_port(un.sun_path, len > offsetof(sockaddr_un, sun_path) ? len - offsetof(sockaddr_un, sun_path) : 0);
      if (port < 0) return write_local(dst, size);
      uint8_t in[16] = {16, 2, uint8_t(port >> 8), uint8_t(port), 127, 0, 0, 1};
      memcpy(dst, in, std::min(*size, 16u));
      *size = 16;
      return;
    }
    if (storage.ss_family != AF_INET && storage.ss_family != AF_INET6) {
      *size = 0;
      return;
    }
    uint8_t family = storage.ss_family == AF_INET ? 2 : 30;
    if (storage.ss_family == AF_INET6) {
      auto& scope = reinterpret_cast<sockaddr_in6&>(storage).sin6_scope_id;
      scope = net_guest_index(scope);
    }
    auto* bytes = reinterpret_cast<uint8_t*>(&storage);
    bytes[0] = len;
    bytes[1] = family;
    memcpy(dst, bytes, std::min(*size, len));
    *size = len;
  }

  void write_local(void* dst, uint32_t* size) {
    const auto& un = reinterpret_cast<const sockaddr_un&>(storage);
    uint8_t out[kDarwinUnixSize] = {};
    uint32_t n = 2;
    size_t have = len > offsetof(sockaddr_un, sun_path) ? len - offsetof(sockaddr_un, sun_path) : 0;
    std::string_view host(un.sun_path, strnlen(un.sun_path, have));
    std::string_view root(path::root(), path::root_len());
    if (!host.empty() && host.starts_with(root) &&
        (host.size() == root.size() || host[root.size()] == '/')) {
      std::string_view guest = host.substr(root.size());
      if (guest.empty()) guest = "/";
      if (guest.size() < kDarwinUnixPath) {
        memcpy(out + 2, guest.data(), guest.size());
        n = static_cast<uint32_t>(2 + guest.size() + 1);
      }
    }
    out[0] = static_cast<uint8_t>(n);
    out[1] = 1;
    memcpy(dst, out, std::min(*size, n));
    *size = n;
  }
};

int lo_route(int fd, Address& dst, bool binding, bool* done) {
  *done = false;
  if (dst.storage.ss_family != AF_INET) return 0;
  const auto& in = reinterpret_cast<const sockaddr_in&>(dst.storage);
  uint32_t port = ntohs(in.sin_port), ip = ntohl(in.sin_addr.s_addr);
  bool loop = ip == kLoopback;
  if (!binding && !loop) {
    int domain = 0;
    socklen_t n = sizeof domain;
    if (getsockopt(fd, SOL_SOCKET, SO_DOMAIN, &domain, &n) == 0 && domain == AF_UNIX && lo_bound_port(fd) >= 0)
      return d::err(ENETUNREACH);
    return 0;
  }
  int own = lo_bound_port(fd);
  if (binding) {
    if (own >= 0) return d::EINVAL_;
    if (!port || port >= kLoPrivileged || !loop || !inet_udp(fd)) return 0;
    *done = true;
    return lo_convert(fd, port);
  }
  if (own < 0) {
    if (!port || port >= kLoPrivileged || !inet_udp(fd)) return 0;
    sockaddr_in self{};
    socklen_t self_len = sizeof self;
    uint32_t keep = getsockname(fd, reinterpret_cast<sockaddr*>(&self), &self_len) == 0 &&
                    self.sin_family == AF_INET ? ntohs(self.sin_port) : 0;
    int e = lo_convert(fd, keep);
    if (e && keep) e = lo_convert(fd, 0);
    if (e) return e;
  }
  auto& un = reinterpret_cast<sockaddr_un&>(dst.storage);
  return lo_name(port, &un, &dst.len, dst.lo_dir) ? 0 : d::err(errno);
}

bool lo_routed(const Address& dst) { return dst.storage.ss_family == AF_UNIX && dst.dir < 0 && lo_port(
    reinterpret_cast<const sockaddr_un&>(dst.storage).sun_path, sizeof(sockaddr_un) - offsetof(sockaddr_un, sun_path)) >= 0; }

Sys lo_sent(const Address& dst, bool dgram, long r, size_t size) {
  if (r < 0 && (errno == ENOENT || errno == ECONNREFUSED) && lo_routed(dst)) return Sys::ok(size);
  return sent(dgram, r);
}

Sys lo_connected(int fd, const Address& dst, Sys r) {
  if (!lo_routed(dst)) return r;
  int own = lo_bound_port(fd);
  int port = lo_port(reinterpret_cast<const sockaddr_un&>(dst.storage).sun_path, sizeof(sockaddr_un::sun_path));
  if (own >= 0 && port > 0) g_lo_peers[own] = static_cast<uint16_t>(port);
  if (r.err == d::err(ENOENT)) return Sys::fail(d::err(ECONNREFUSED));
  return r;
}

int message_flags(uint32_t flags) {
  return ((flags & 0x1) ? MSG_OOB : 0) | ((flags & 2) ? MSG_PEEK : 0) |
         ((flags & 0x40) ? MSG_WAITALL : 0) | ((flags & 0x80) ? MSG_DONTWAIT : 0);
}

constexpr int kDarwinSolSocket = 0xffff;
constexpr uint32_t kDarwinCmsgHeader = 12;
constexpr uint32_t kMaxPassedFds = 253;
constexpr uint32_t darwin_cmsg_align(uint32_t n) { return (n + 3) & ~3u; }

constexpr int kRecvDst = 7, kRecvIf = 20, kRecvTtl = 24, kPktInfo = 26;
constexpr unsigned kDstBit = 1, kIfBit = 2, kInfoBit = 4;
std::atomic<uint64_t> g_ip_controls[kInertBits]{};

std::atomic<uint64_t>* ip_control_slot(int fd, uint64_t& key) {
  struct stat st{};
  if (fstat(fd, &st)) return nullptr;
  key = uint64_t(st.st_ino) << 3;
  auto* oldest = &g_ip_controls[st.st_ino % kInertBits];
  for (unsigned n = 0; n < kInertBits; ++n) {
    auto* slot = &g_ip_controls[(st.st_ino + n) % kInertBits];
    uint64_t entry = slot->load(std::memory_order_relaxed);
    if (!entry || (entry & ~7ull) == key) return slot;
    if (entry < oldest->load(std::memory_order_relaxed)) oldest = slot;
  }
  return oldest;
}

unsigned ip_control_mask(int fd) {
  uint64_t key;
  auto* slot = ip_control_slot(fd, key);
  uint64_t entry = slot ? slot->load(std::memory_order_relaxed) : 0;
  return slot && (entry & ~7ull) == key ? entry & 7 : 0;
}

Sys ip_receive_option(int fd, const uint64_t* a, bool get) {
  unsigned bit = a[2] == kRecvDst ? kDstBit : a[2] == kRecvIf ? kIfBit : kInfoBit;
  int value;
  if (get && !vm::range_in_guest(a[4], sizeof(socklen_t))) return Sys::fail(d::EFAULT_);
  if (get ? *gp<socklen_t>(a[4]) < sizeof value : a[4] != sizeof value)
    return Sys::fail(d::EINVAL_);
  if (!vm::range_in_guest(a[3], sizeof value)) return Sys::fail(d::EFAULT_);
  if (get) {
    value = !!(ip_control_mask(fd) & bit);
    memcpy(gp<void>(a[3]), &value, sizeof value);
    *gp<socklen_t>(a[4]) = sizeof value;
    return Sys::ok();
  }
  memcpy(&value, gp<void>(a[3]), sizeof value);
  uint64_t key;
  auto* slot = ip_control_slot(fd, key);
  if (!slot) return Sys::fail(d::err(errno));
  uint64_t entry = slot->load();
  unsigned mask = (entry & ~7ull) == key ? entry & 7 : 0;
  mask = value ? mask | bit : mask & ~bit;
  int enable = mask != 0;
  if (setsockopt(fd, IPPROTO_IP, IP_PKTINFO, &enable, sizeof enable)) return Sys::fail(d::err(errno));
  slot->store(key | mask);
  return Sys::ok();
}

int control_to_host(uint64_t addr, uint32_t len, std::vector<uint8_t>& out) {
  if (!vm::range_in_guest(addr, len)) return d::EFAULT_;
  const uint8_t* p = gp<uint8_t>(addr);
  std::vector<int> fds;
  fds.reserve(kMaxPassedFds);
  for (uint32_t at = 0; len - at >= kDarwinCmsgHeader;) {
    uint32_t clen;
    int32_t level, type;
    memcpy(&clen, p + at, 4);
    memcpy(&level, p + at + 4, 4);
    memcpy(&type, p + at + 8, 4);
    if (clen < kDarwinCmsgHeader || clen > len - at) return d::EINVAL_;
    if (level == IPPROTO_IP && type == kPktInfo) {
      static_assert(sizeof(in_pktinfo) == 12);
      if (clen != kDarwinCmsgHeader + sizeof(in_pktinfo) || !out.empty()) return d::EINVAL_;
      in_pktinfo info{};
      memcpy(&info, p + at + kDarwinCmsgHeader, sizeof info);
      if (info.ipi_ifindex) {
        info.ipi_ifindex = net_host_index(info.ipi_ifindex);
        if (!info.ipi_ifindex) return d::ENXIO_;
      }
      out.assign(CMSG_SPACE(sizeof info), 0);
      auto* c = reinterpret_cast<cmsghdr*>(out.data());
      c->cmsg_len = CMSG_LEN(sizeof info);
      c->cmsg_level = IPPROTO_IP;
      c->cmsg_type = IP_PKTINFO;
      memcpy(CMSG_DATA(c), &info, sizeof info);
      at += clen;
      continue;
    }
    if (level != kDarwinSolSocket || type != SCM_RIGHTS) return d::ENOTSUP_;
    if ((clen - kDarwinCmsgHeader) % 4) return d::EINVAL_;
    uint32_t count = (clen - kDarwinCmsgHeader) / 4;
    if (count > kMaxPassedFds - fds.size()) return d::EINVAL_;
    for (uint32_t i = 0; i < count; ++i) {
      int fd;
      memcpy(&fd, p + at + kDarwinCmsgHeader + 4 * i, 4);
      if (torch::is_writable_fd(fd)) return d::EPERM_;
      fds.push_back(fd);
    }
    at += darwin_cmsg_align(clen);
  }
  if (fds.empty()) return 0;
  if (!out.empty()) return d::EINVAL_;
  out.assign(CMSG_SPACE(fds.size() * sizeof(int)), 0);
  auto* c = reinterpret_cast<cmsghdr*>(out.data());
  c->cmsg_len = CMSG_LEN(fds.size() * sizeof(int));
  c->cmsg_level = SOL_SOCKET;
  c->cmsg_type = SCM_RIGHTS;
  memcpy(CMSG_DATA(c), fds.data(), fds.size() * sizeof(int));
  return 0;
}

uint32_t control_to_guest(int fd, msghdr& msg, uint8_t* dst, uint32_t room, bool* truncated) {
  uint32_t at = 0;
  auto put_ip = [&](int type, const void* bytes, uint32_t size) {
    uint32_t len = kDarwinCmsgHeader + size;
    if (len > room - at) {
      *truncated = true;
      return;
    }
    uint32_t padded = std::min(room - at, darwin_cmsg_align(len));
    memset(dst + at, 0, padded);
    memcpy(dst + at, &len, 4);
    memcpy(dst + at + 8, &type, 4);
    memcpy(dst + at + kDarwinCmsgHeader, bytes, size);
    at += padded;
  };
  for (cmsghdr* c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
    if (c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_PKTINFO &&
        c->cmsg_len == CMSG_LEN(sizeof(in_pktinfo))) {
      in_pktinfo info{};
      memcpy(&info, CMSG_DATA(c), sizeof info);
      unsigned mask = ip_control_mask(fd);
      if (mask & kDstBit) put_ip(kRecvDst, &info.ipi_addr, sizeof info.ipi_addr);
      if (mask & (kIfBit | kInfoBit)) {
        uint16_t index = net_guest_index(info.ipi_ifindex);
        if (mask & kIfBit) {
          uint8_t sdl[24] = {24, 18};
          memcpy(sdl + 2, &index, 2);
          if (index) {
            sdl[4] = index == 1 ? 24 : 6;
            sdl[5] = 3;
            memcpy(sdl + 8, index == 1 ? "lo0" : "en0", 3);
          }
          put_ip(kRecvIf, sdl, sizeof sdl);
        }
        if (mask & kInfoBit) {
          info.ipi_ifindex = index;
          info.ipi_spec_dst = {};
          put_ip(kPktInfo, &info, sizeof info);
        }
      }
      continue;
    }
    if (c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_TTL && c->cmsg_len == CMSG_LEN(sizeof(int))) {
      int ttl;
      memcpy(&ttl, CMSG_DATA(c), sizeof ttl);
      uint8_t byte = static_cast<uint8_t>(ttl);
      put_ip(kRecvTtl, &byte, 1);
      continue;
    }
    if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) continue;
    size_t n = (c->cmsg_len - CMSG_LEN(0)) / sizeof(int);
    const int* fds = reinterpret_cast<const int*>(CMSG_DATA(c));
    size_t fit = room >= at + kDarwinCmsgHeader ? (room - at - kDarwinCmsgHeader) / 4 : 0;
    fit = std::min(fit, n);
    for (size_t i = fit; i < n; ++i) close(fds[i]);
    if (fit < n) *truncated = true;
    if (!fit) continue;
    uint32_t clen = static_cast<uint32_t>(kDarwinCmsgHeader + fit * 4);
    int32_t level = kDarwinSolSocket, type = SCM_RIGHTS;
    memcpy(dst + at, &clen, 4);
    memcpy(dst + at + 4, &level, 4);
    memcpy(dst + at + 8, &type, 4);
    memcpy(dst + at + kDarwinCmsgHeader, fds, fit * 4);
    for (size_t i = 0; i < fit; ++i) set_inert_ctl(fds[i], false);
    at = std::min(room, darwin_cmsg_align(clen) + at);
  }
  if (msg.msg_flags & MSG_CTRUNC) *truncated = true;
  return at;
}

bool global_ipv6_unreachable(int fd, const sockaddr* sa);



Sys socket_message(int fd, uint64_t addr, int flags, bool receive) {
  struct Header {
    uint64_t name;
    uint32_t name_len;
    iovec* iov;
    int32_t count;
    uint64_t control;
    uint32_t control_len, flags;
  };
  if (!vm::range_in_guest(addr, sizeof(Header))) return Sys::fail(d::EFAULT_);
  auto& result = *gp<Header>(addr);
  Header h = result;
  if (h.count < 0 || h.count > 1024) return Sys::fail(d::EINVAL_);
  if (h.count > 0) {
    uint64_t iov_addr = reinterpret_cast<uint64_t>(h.iov);
    if (!vm::range_in_guest(iov_addr, static_cast<uint64_t>(h.count) * sizeof(iovec)))
      return Sys::fail(d::EFAULT_);
    for (int32_t i = 0; i < h.count; ++i) {
      uint64_t base = reinterpret_cast<uint64_t>(h.iov[i].iov_base);
      if (h.iov[i].iov_len && !vm::range_in_guest(base, h.iov[i].iov_len))
        return Sys::fail(d::EFAULT_);
    }
  }
  msghdr msg{};
  msg.msg_iov = h.iov;
  msg.msg_iovlen = h.count;
  Address peer;
  if (h.name) {
    if (receive) {
      if (!vm::range_in_guest(h.name, std::min(h.name_len, kAddressMax))) return Sys::fail(d::EFAULT_);
    } else if (int e = peer.read(h.name, h.name_len)) {
      return Sys::fail(e);
    } else {
      bool done;
      if (int e2 = lo_route(fd, peer, false, &done)) return Sys::fail(e2);
    }
    msg.msg_name = peer.ptr();
    msg.msg_namelen = peer.len;
  }
  std::vector<uint8_t> control;
  if (!receive) {
    if (net_ctl_fd(fd)) {
      std::vector<uint8_t> flat;
      for (int32_t i = 0; i < h.count; ++i) {
        if (h.iov[i].iov_len > 65536 - flat.size()) return Sys::fail(d::EINVAL_);
        uint64_t base = reinterpret_cast<uint64_t>(h.iov[i].iov_base);
        if (h.iov[i].iov_len && !vm::range_in_guest(base, h.iov[i].iov_len)) return Sys::fail(d::EFAULT_);
        const auto* p = static_cast<const uint8_t*>(h.iov[i].iov_base);
        flat.insert(flat.end(), p, p + h.iov[i].iov_len);
      }
      return net_ctl_write(fd, flat.data(), flat.size());
    }
    if (h.name && !lo_routed(peer) && global_ipv6_unreachable(fd, peer.ptr())) {
      return Sys::fail(d::err(ENETUNREACH));
    }
    if (h.control && h.control_len) {
      if (int e = control_to_host(h.control, h.control_len, control)) return Sys::fail(e);
      msg.msg_control = control.empty() ? nullptr : control.data();
      msg.msg_controllen = control.size();
    }
    bool dgram = local_dgram(fd);
    int sflags = flags | MSG_NOSIGNAL | (is_inert_ctl(fd) || dgram ? MSG_DONTWAIT : 0);
    size_t size = 0;
    for (int32_t i = 0; i < h.count; ++i) size += h.iov[i].iov_len;
    long r = sendmsg(fd, &msg, sflags);
    if (r < 0 && !h.name && net_lo_reconnect(fd)) r = sendmsg(fd, &msg, sflags);
    return lo_sent(peer, dgram, r, size);
  }
  uint32_t control_room = h.control ? h.control_len : 0;
  if (control_room) {
    if (!vm::range_in_guest(h.control, control_room)) return Sys::fail(d::EFAULT_);
    uint32_t fds = std::min(kMaxPassedFds, control_room / 4);
    control.assign(std::max<size_t>(CMSG_SPACE(fds * sizeof(int)),
                                   CMSG_SPACE(sizeof(in_pktinfo)) + CMSG_SPACE(sizeof(int))), 0);
    msg.msg_control = control.data();
    msg.msg_controllen = control.size();
  }
  ssize_t r = recvmsg(fd, &msg, flags);
  if (r < 0 && errno == EFAULT) {
    bool prepared = false;
    for (int32_t i = 0; i < h.count; ++i) {
      if (h.iov[i].iov_len &&
          memobj::prepare_write(reinterpret_cast<uint64_t>(h.iov[i].iov_base), h.iov[i].iov_len))
        prepared = true;
    }
    if (prepared) r = recvmsg(fd, &msg, flags);
  }
  if (r < 0) return Sys::fail(d::err(errno));
  if (h.name) {
    peer.len = msg.msg_namelen;
    peer.write(gp<void>(h.name), &h.name_len);
    result.name_len = h.name_len;
  }
  bool truncated = (msg.msg_flags & MSG_CTRUNC) != 0;
  result.control_len = control_room ? control_to_guest(fd, msg, gp<uint8_t>(h.control), control_room, &truncated) : 0;
  result.flags = ((msg.msg_flags & MSG_OOB) ? 0x1u : 0u) |
                 ((msg.msg_flags & MSG_EOR) ? 0x8u : 0u) |
                 ((msg.msg_flags & MSG_TRUNC) ? 0x10u : 0u) |
                 (truncated ? 0x20u : 0u);
  return Sys::ok(r);
}

Sys open_socket(int domain, int type, int protocol) {
  if (domain == 2 || domain == 30) {
    if ((type != SOCK_STREAM && type != SOCK_DGRAM) ||
        (protocol && protocol != IPPROTO_TCP && protocol != IPPROTO_UDP))
      return Sys::fail(d::EPROTONOSUPPORT_);
    int fd = socket(domain == 2 ? AF_INET : AF_INET6, type, protocol);
    if (fd >= 0) set_inert_ctl(fd, false);
    if (fd >= 0 && type == SOCK_STREAM) kevent::socket_waiting(fd);
    return host(fd);
  }
  if (domain == 1) {
    if (type != SOCK_STREAM && type != SOCK_DGRAM && type != SOCK_SEQPACKET)
      return Sys::fail(d::err(EPROTOTYPE));
    if (protocol) return Sys::fail(d::EPROTONOSUPPORT_);
    int fd = socket(AF_UNIX, type, 0);
    if (fd >= 0) set_inert_ctl(fd, false);
    if (fd >= 0 && type != SOCK_DGRAM) kevent::socket_waiting(fd);
    return host(fd);
  }
  if (domain == 17) return open_route_socket(type);
  if (domain == 32 && protocol == 1) {
    const char* wifi = getenv("IDROID_WIFI");
    if (wifi && !strcmp(wifi, "1") && !strcmp(g_exe_path, "/usr/sbin/wifid")) {
      int pair[2];
      if (socketpair(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0, pair)) return host(-1);
      int peer = fcntl(pair[1], F_DUPFD_CLOEXEC, 900);
      close(pair[1]);
      if (peer < 0 || pair[0] >= kInertBits) {
        if (peer >= 0) close(peer);
        close(pair[0]);
        return Sys::fail(d::EMFILE_);
      }
      wifi_peer[pair[0]] = -peer;
      return Sys::ok(pair[0]);
    }
    if (::idroid::wifi::enabled()) {
      int fd = ::idroid::wifi::open_kev_socket();
      if (fd >= 0) {
        set_inert_ctl(fd, false);
        return Sys::ok(fd);
      }
    }
    int fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (fd >= 0) set_inert_ctl(fd, false);
    return host(fd);
  }
  if (domain == 32 && protocol == 2) {
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0, pair)) return Sys::fail(d::err(errno));
    int keep = fcntl(pair[1], F_DUPFD_CLOEXEC, 900);
    close(pair[1]);
    if (keep < 0) { close(pair[0]); return Sys::fail(d::EMFILE_); }
    set_inert_ctl(pair[0], true);
    ctl_register(pair[0], keep);
    kevent::socket_waiting(pair[0]);
    return Sys::ok(pair[0]);
  }
  ILOG(kMissing, "socket domain %d type %d protocol %d (%s)", domain, type, protocol, g_exe_path);
  return Sys::fail(d::EAFNOSUPPORT_);
}

bool loopback(const sockaddr_storage& ss) {
  if (ss.ss_family == AF_INET)
    return (ntohl(reinterpret_cast<const sockaddr_in&>(ss).sin_addr.s_addr) >> 24) == 127;
  if (ss.ss_family == AF_INET6) {
    const in6_addr& a6 = reinterpret_cast<const sockaddr_in6&>(ss).sin6_addr;
    return IN6_IS_ADDR_LOOPBACK(&a6) || (IN6_IS_ADDR_V4MAPPED(&a6) && a6.s6_addr[12] == 127);
  }
  return true;
}

Sys listen_socket(int fd, int backlog) {
  int domain = 0;
  socklen_t len = sizeof domain;
  if (!getsockopt(fd, SOL_SOCKET, SO_DOMAIN, &domain, &len) && (domain == AF_INET || domain == AF_INET6) &&
      setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, "lo", 3) != 0)
    ILOG(kMissing, "listen fd %d: not bound to the loopback interface (%s)", fd, strerror(errno));
  return host(listen(fd, backlog));
}

Sys accept_socket(int fd, uint64_t dst, uint64_t len) {
  if (dst && (!vm::range_in_guest(len, 4) || !vm::range_in_guest(dst, std::min(*gp<uint32_t>(len), kAddressMax))))
    return Sys::fail(d::EFAULT_);
  Address peer;
  int conn = accept(fd, peer.ptr(), &peer.len);
  if (conn < 0) return Sys::fail(d::err(errno));
  char dev[16] = {};
  socklen_t dev_len = sizeof dev;
  bool local = !getsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, dev, &dev_len) && !strcmp(dev, "lo");
  if (!local && !loopback(peer.storage)) {
    close(conn);
    return Sys::fail(d::err(ECONNABORTED));
  }
  set_inert_ctl(conn, false);
  int flags = fcntl(fd, F_GETFL);
  if (flags >= 0 && (flags & O_NONBLOCK)) fcntl(conn, F_SETFL, fcntl(conn, F_GETFL) | O_NONBLOCK);
  if (dst) peer.write(gp<void>(dst), gp<uint32_t>(len));
  return Sys::ok(static_cast<uint64_t>(conn));
}

bool global_ipv6_unreachable(int fd, const sockaddr* sa) {
  if (fd < 0 || !sa || sa->sa_family != AF_INET6) return false;
  int dom = 0;
  socklen_t dom_len = sizeof dom;
  if (getsockopt(fd, SOL_SOCKET, SO_DOMAIN, &dom, &dom_len) != 0 || dom != AF_INET6)
    return false;
  const auto* s6 = reinterpret_cast<const sockaddr_in6*>(sa);
  const in6_addr& a6 = s6->sin6_addr;
  if (IN6_IS_ADDR_LOOPBACK(&a6) || IN6_IS_ADDR_UNSPECIFIED(&a6) || IN6_IS_ADDR_V4MAPPED(&a6))
    return false;
  if (a6.s6_addr[0] == 0xff) return false;                                     
  if (a6.s6_addr[0] == 0xfe && (a6.s6_addr[1] & 0xc0) == 0x80) return false;  
  if ((a6.s6_addr[0] & 0xfe) == 0xfc) return false;                            
  int p = socket(AF_INET6, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  if (p < 0) return errno == EAFNOSUPPORT || errno == EPROTONOSUPPORT;
  sockaddr_in6 probe = *s6;
  if (!probe.sin6_port) probe.sin6_port = htons(443);
  bool bad = connect(p, reinterpret_cast<const sockaddr*>(&probe), sizeof probe) < 0 &&
             (errno == ENETUNREACH || errno == EHOSTUNREACH || errno == EADDRNOTAVAIL || errno == EACCES);
  close(p);
  return bad;
}

Sys connect_socket(int fd, Address& dst) {
  if (!lo_routed(dst) && global_ipv6_unreachable(fd, dst.ptr())) {
    kevent::socket_ready(fd);
    return Sys::fail(d::err(ENETUNREACH));
  }
  bool relayed = false;
  if (!accessory_route(fd, dst.storage, &relayed)) return Sys::fail(d::err(ENETUNREACH));
  Sys result = relayed ? Sys::ok() : host(connect(fd, dst.ptr(), dst.len));
  if (result.err == d::EINPROGRESS_ && dst.storage.ss_family == AF_INET) {
    pollfd waitfd{fd, POLLOUT, 0};
    if (poll(&waitfd, 1, 150) > 0 && (waitfd.revents & (POLLERR | POLLHUP)) == 0) {
      sockaddr_storage peer{};
      socklen_t plen = sizeof peer;
      if (!getpeername(fd, reinterpret_cast<sockaddr*>(&peer), &plen)) result = Sys::ok();
    }
  }
  if (!result.err || result.err == d::EINPROGRESS_) kevent::socket_connecting(fd);
  else kevent::socket_ready(fd);
  return result;
}

Sys bound_interface(int fd, int level, const uint64_t* a, bool get) {
  const bool multicast = level == IPPROTO_IPV6 && a[2] == 9;
  const int option = multicast ? IPV6_MULTICAST_IF : level == IPPROTO_IP ? IP_UNICAST_IF : IPV6_UNICAST_IF;
  uint32_t index = 0;
  if (!get) {
    if (a[4] != sizeof index) return Sys::fail(d::EINVAL_);
    if (!vm::range_in_guest(a[3], sizeof index)) return Sys::fail(d::EFAULT_);
    memcpy(&index, gp<void>(a[3]), sizeof index);
    if (index) {
      index = net_host_index(index);
      if (!index) return Sys::fail(d::ENXIO_);
      if (!multicast) index = htonl(index);
    }
    return host(setsockopt(fd, level, option, &index, sizeof index));
  }
  socklen_t size = sizeof index;
  if (!vm::range_in_guest(a[4], sizeof size) || !vm::range_in_guest(a[3], sizeof index))
    return Sys::fail(d::EFAULT_);
  if (*gp<socklen_t>(a[4]) < size) return Sys::fail(d::EINVAL_);
  if (getsockopt(fd, level, option, &index, &size) < 0) return Sys::fail(d::err(errno));
  if (index) {
    index = net_guest_index(multicast ? index : ntohl(index));
    if (!index) return Sys::fail(d::ENXIO_);
  }
  memcpy(gp<void>(a[3]), &index, sizeof index);
  *gp<socklen_t>(a[4]) = sizeof index;
  return Sys::ok();
}

template <typename T>
Sys option_result(const uint64_t* a, const T& value) {
  socklen_t n = 0;
  if (a[3] && !copy_in(&n, a[4], sizeof n)) return Sys::fail(d::EFAULT_);
  n = std::min<socklen_t>(n, sizeof value);
  if ((n && !copy_out(a[3], &value, n)) || !copy_out(a[4], &n, sizeof n)) return Sys::fail(d::EFAULT_);
  return Sys::ok();
}

Sys queued_bytes(int fd, const uint64_t* a, bool read) {
  int bytes = 0;
  if (ioctl(fd, read ? FIONREAD : TIOCOUTQ, &bytes) < 0) {
    int error = errno, listening = 0;
    socklen_t n = sizeof listening;
    if (error != EINVAL || getsockopt(fd, SOL_SOCKET, SO_ACCEPTCONN, &listening, &n) || !listening)
      return Sys::fail(d::err(error));
    bytes = 0;
  }
  return option_result(a, bytes);
}

Sys socket_linger(int fd, const uint64_t* a, bool get, bool ticks) {
  linger value{};
  if (get) {
    socklen_t n = sizeof value;
    if (getsockopt(fd, SOL_SOCKET, SO_LINGER, &value, &n)) return Sys::fail(d::err(errno));
    if (ticks) value.l_linger *= 100;
    return option_result(a, value);
  }
  if (a[4] < sizeof value) return Sys::fail(d::EINVAL_);
  if (!copy_in(&value, a[3], sizeof value)) return Sys::fail(d::EFAULT_);
  if (value.l_linger < 0 || value.l_linger > (ticks ? INT16_MAX : INT16_MAX / 100))
    return Sys::fail(d::err(EDOM));
  if (ticks) value.l_linger = (value.l_linger + 99) / 100;
  return host(setsockopt(fd, SOL_SOCKET, SO_LINGER, &value, sizeof value));
}

struct ConnectionInfo {
  uint8_t state, send_scale, receive_scale, pad;
  uint32_t options, flags, rto, mss, threshold, cwnd, send_window, queued, receive_window;
  uint32_t last_rtt, srtt, rtt_var, fast_open;
  uint64_t sent_packets, sent_bytes, resent_bytes, received_packets, received_bytes, reordered_bytes, resent_packets;
};
static_assert(sizeof(ConnectionInfo) == 112);

#pragma pack(push, 4)
struct TcpInfo {
  uint8_t state, options, send_scale, receive_scale;
  uint32_t flags, rto, send_mss, receive_mss, last_rtt, srtt, rtt_var, min_rtt;
  uint32_t threshold, cwnd, receive_window, send_window, send_next, receive_next, last_interface, queued;
  uint64_t sent_packets, sent_bytes, resent_bytes, unacked_bytes, received_packets, received_bytes;
  uint8_t reserved[168];
  uint64_t resent_packets;
  uint8_t tail[132];
};
#pragma pack(pop)
static_assert(offsetof(TcpInfo, sent_packets) == 68 && offsetof(TcpInfo, resent_packets) == 284);
static_assert(sizeof(TcpInfo) == 424);

uint8_t tcp_state(uint8_t state) {
  constexpr uint8_t states[] = {0, 4, 2, 3, 6, 9, 10, 0, 5, 8, 1, 7, 3};
  return state < std::size(states) ? states[state] : 0;
}

Sys tcp_info_option(int fd, const uint64_t* a, bool public_info) {
  tcp_info t{};
  socklen_t len = sizeof t;
  if (getsockopt(fd, IPPROTO_TCP, TCP_INFO, &t, &len)) return Sys::fail(d::err(errno));
  auto ms = [](uint32_t us) { return us / 1000 + (us % 1000 != 0); };
  auto bytes = [&](uint32_t segments) {
    return static_cast<uint32_t>(std::min<uint64_t>(uint64_t{segments} * t.tcpi_snd_mss, UINT32_MAX));
  };
  TcpInfo info{};
  info.state = tcp_state(t.tcpi_state);
  info.options = t.tcpi_options & 0xf;
  info.send_scale = t.tcpi_snd_wscale;
  info.receive_scale = t.tcpi_rcv_wscale;
  info.flags = t.tcpi_ca_state == TCP_CA_Recovery || t.tcpi_ca_state == TCP_CA_Loss;
  info.rto = ms(t.tcpi_rto);
  info.send_mss = t.tcpi_snd_mss;
  info.receive_mss = t.tcpi_rcv_mss;
  info.srtt = ms(t.tcpi_rtt);
  info.rtt_var = ms(t.tcpi_rttvar);
  info.min_rtt = ms(t.tcpi_min_rtt);
  info.threshold = bytes(t.tcpi_snd_ssthresh);
  info.cwnd = bytes(t.tcpi_snd_cwnd);
  auto windows = [&]<typename T>(const T& tcp) {
    if constexpr (requires { tcp.tcpi_snd_wnd; }) info.send_window = tcp.tcpi_snd_wnd;
    if constexpr (requires { tcp.tcpi_rcv_wnd; }) info.receive_window = tcp.tcpi_rcv_wnd;
  };
  windows(t);
  int queued = 0;
  if (info.state >= 4 && !ioctl(fd, TIOCOUTQ, &queued) && queued > 0) info.queued = queued;
  if (info.queued > t.tcpi_notsent_bytes) info.unacked_bytes = info.queued - t.tcpi_notsent_bytes;
  info.sent_packets = t.tcpi_data_segs_out;
  info.sent_bytes = t.tcpi_bytes_sent;
  info.resent_bytes = t.tcpi_bytes_retrans;
  info.resent_packets = t.tcpi_total_retrans;
  info.received_packets = t.tcpi_data_segs_in;
  info.received_bytes = t.tcpi_bytes_received;
  if (public_info) {
    ConnectionInfo result{info.state, info.send_scale, info.receive_scale, 0,
                          info.options, info.flags, info.rto, info.send_mss, info.threshold, info.cwnd,
                          info.send_window, info.queued, info.receive_window, info.last_rtt, info.srtt,
                          info.rtt_var, 0, info.sent_packets, info.sent_bytes, info.resent_bytes,
                          info.received_packets, info.received_bytes, 0, info.resent_packets};
    return option_result(a, result);
  }
  sockaddr_storage peer{};
  len = sizeof peer;
  if (!getpeername(fd, reinterpret_cast<sockaddr*>(&peer), &len))
    info.last_interface = loopback(peer) ? 1 : kInterfaceIndex;
  return option_result(a, info);
}

Sys socket_option(int fd, const uint64_t* a, bool get) {
  int level = a[1], opt = a[2];
  int domain;
  socklen_t domain_len = sizeof domain;
  if (getsockopt(fd, SOL_SOCKET, SO_DOMAIN, &domain, &domain_len) < 0) {
    if (errno == EBADF) return Sys::fail(d::EBADF_);
    if (get && a[3] && a[4]) {
      if (!vm::range_in_guest(a[4], sizeof(uint32_t))) return Sys::fail(d::EFAULT_);
      uint32_t n = std::min(*gp<uint32_t>(a[4]), 4096u);
      if (n && !vm::range_in_guest(a[3], n)) return Sys::fail(d::EFAULT_);
      if (n) memset(gp<void>(a[3]), 0, n);
    }
    return Sys::ok();
  }
  if (domain == AF_UNIX && get && level == 0 && opt == 2) {
    if (!a[3] || !a[4]) return Sys::fail(d::EFAULT_);
    if (!vm::range_in_guest(a[4], sizeof(uint32_t))) return Sys::fail(d::EFAULT_);
    uint32_t cap = *gp<uint32_t>(a[4]);
    if (cap < sizeof(int32_t)) return Sys::fail(d::EINVAL_);
    if (!vm::range_in_guest(a[3], sizeof(int32_t))) return Sys::fail(d::EFAULT_);
    ucred peer{};
    socklen_t peer_len = sizeof peer;
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &peer_len) < 0) return Sys::fail(d::err(errno));
    int32_t gpid = peer.pid > 0 ? proc::guest_pid_of(peer.pid) : -1;
    if (gpid <= 0) return Sys::fail(d::ESRCH_);
    memcpy(gp<void>(a[3]), &gpid, sizeof gpid);
    uint32_t out_len = sizeof gpid;
    memcpy(gp<void>(a[4]), &out_len, sizeof out_len);
    return Sys::ok();
  }
  if (level == 0xffff && (opt == 0x1020 || opt == 0x1024)) {
    if (!get) return Sys::fail(d::ENOPROTOOPT_);
    if (!vm::range_in_guest(a[4], sizeof(socklen_t))) return Sys::fail(d::EFAULT_);
    auto* len = gp<socklen_t>(a[4]);
    if (*len < sizeof(int)) return Sys::fail(d::EINVAL_);
    if (!vm::range_in_guest(a[3], sizeof(int))) return Sys::fail(d::EFAULT_);
    int value = 0;
    if (ioctl(fd, opt == 0x1020 ? FIONREAD : TIOCOUTQ, &value) < 0) {
      int error = errno, listening = 0;
      socklen_t n = sizeof listening;
      if (getsockopt(fd, SOL_SOCKET, SO_ACCEPTCONN, &listening, &n) || !listening)
        return Sys::fail(d::err(error));
    }
    memcpy(gp<void>(a[3]), &value, sizeof value);
    *len = sizeof value;
    return Sys::ok();
  }
  if (domain != AF_INET && domain != AF_INET6 && !(domain == AF_UNIX && level == 0xffff && lo_bound_port(fd) >= 0)) {
    if (get && a[3] && a[4]) {
      if (!vm::range_in_guest(a[4], sizeof(uint32_t))) return Sys::fail(d::EFAULT_);
      uint32_t n = std::min(*gp<uint32_t>(a[4]), 4096u);
      if (n && !vm::range_in_guest(a[3], n)) return Sys::fail(d::EFAULT_);
      if (n) memset(gp<void>(a[3]), 0, n);
    }
    return Sys::ok();
  }
  if ((level == IPPROTO_IP && opt == 25) || (level == IPPROTO_IPV6 && (opt == 125 || opt == 9)))
    return bound_interface(fd, level, a, get);
  if (level == IPPROTO_IP && (opt == kRecvDst || opt == kRecvIf || opt == kPktInfo))
    return ip_receive_option(fd, a, get);
  const bool out_if = get && level == IPPROTO_IP && opt == kIpOutIf;
  const int darwin_level = level, darwin_opt = opt;
  bool nosigpipe = false;
  bool policy = false;
  bool uuid_policy = false;
  bool bytes_policy = false;
  bool is_timeval = false;
  bool known = true;
  if (out_if) {
  } else if (level == 0xffff) {
    
    constexpr int kSoAcceptConn = 0x0002;
    constexpr int kSoReuseAddr = 0x0004;
    constexpr int kSoKeepAlive = 0x0008;
    constexpr int kSoDontRoute = 0x0010;
    constexpr int kSoBroadcast = 0x0020;
    constexpr int kSoLinger = 0x0080;
    constexpr int kSoOobInline = 0x0100;
    constexpr int kSoReusePort = 0x0200;
    constexpr int kSoTimestamp = 0x0400;
    constexpr int kSoTimestampMonotonic = 0x0800;
    constexpr int kSoSndBuf = 0x1001;
    constexpr int kSoRcvBuf = 0x1002;
    constexpr int kSoSndLowat = 0x1003;
    constexpr int kSoRcvLowat = 0x1004;
    constexpr int kSoSndTimeo = 0x1005;
    constexpr int kSoRcvTimeo = 0x1006;
    constexpr int kSoError = 0x1007;
    constexpr int kSoType = 0x1008;
    constexpr int kSoNread = 0x1020;
    constexpr int kSoNoSigPipe = 0x1022;
    constexpr int kSoNoAddrErr = 0x1023;
    constexpr int kSoNwrite = 0x1024;
    constexpr int kSoLingerSec = 0x1080;
    constexpr int kSoRestrictions = 0x1081;
    constexpr int kSoTrafficClass = 0x1086;
    constexpr int kSoRecvTrafficClass = 0x1087;
    constexpr int kSoOpportunistic = 0x1102;
    constexpr int kSoRecvAnyIf = 0x1104;
    constexpr int kSoTrafficMgtBackground = 0x1105;
    constexpr int kSoDelegated = 0x1107;
    constexpr int kSoDelegatedUuid = 0x1108;
    constexpr int kSoNecpAttributes = 0x1109;
    constexpr int kSoNecpClientUuid = 0x1111;
    constexpr int kSoExtBkIdle = 0x1114;
    constexpr int kSoNetServiceType = 0x1116;
    constexpr int kSoNetSvcMarkingLevel = 0x1119;
    constexpr int kSoNecpListenUuid = 0x1120;
    constexpr int kSoNoWakeFromSleep = 0x10000;
    constexpr int kSoNoApnFallbk = 0x20000;
    level = SOL_SOCKET;
    switch (opt) {
      case kSoAcceptConn: opt = SO_ACCEPTCONN; break;
      case kSoReuseAddr: opt = SO_REUSEADDR; break;
      case kSoKeepAlive: opt = SO_KEEPALIVE; break;
      case kSoDontRoute: opt = SO_DONTROUTE; break;
      case kSoBroadcast: opt = SO_BROADCAST; break;
      case kSoLinger: case kSoLingerSec: return socket_linger(fd, a, get, opt == kSoLinger);
      case kSoOobInline: opt = SO_OOBINLINE; break;
      case kSoReusePort: opt = SO_REUSEPORT; break;
      case kSoSndBuf: opt = SO_SNDBUF; break;
      case kSoRcvBuf: opt = SO_RCVBUF; break;
      case kSoSndLowat: opt = SO_SNDLOWAT; break;
      case kSoRcvLowat: opt = SO_RCVLOWAT; break;
      case kSoSndTimeo: opt = SO_SNDTIMEO; is_timeval = true; break;
      case kSoRcvTimeo: opt = SO_RCVTIMEO; is_timeval = true; break;
      case kSoError: opt = SO_ERROR; break;
      case kSoType: opt = SO_TYPE; break;
      case kSoNread:
      case kSoNwrite:
        if (!get) return Sys::fail(d::ENOPROTOOPT_);
        return queued_bytes(fd, a, opt == kSoNread);
      case kSoNoSigPipe:
        if (!get) return Sys::ok();
        nosigpipe = true;
        break;
      case kSoTimestamp:
      case kSoTimestampMonotonic:
      case kSoNoAddrErr:
      case kSoRestrictions:
      case kSoTrafficClass:
      case kSoRecvTrafficClass:
      case kSoOpportunistic:
      case kSoRecvAnyIf:
      case kSoTrafficMgtBackground:
      case kSoDelegated:
      case kSoExtBkIdle:
      case kSoNetServiceType:
      case kSoNetSvcMarkingLevel:
      case kSoNoWakeFromSleep:
      case kSoNoApnFallbk:
        if (!get) return Sys::ok();
        policy = true;
        break;
      case kSoDelegatedUuid:
      case kSoNecpClientUuid:
      case kSoNecpListenUuid:
        uuid_policy = true;
        break;
      case kSoNecpAttributes:
        bytes_policy = true;
        break;
      default: known = false; break;
    }
  } else if (level == IPPROTO_IP) {
    switch (opt) {
      case 3: opt = IP_TOS; break;
      case 4: opt = IP_TTL; break;
      case 25: case 28:  
        if (!get) return Sys::ok();
        policy = true;
        break;
      default: known = false; break;
    }
  } else if (level == IPPROTO_TCP) {
    switch (opt) {
      case 1: opt = TCP_NODELAY; break;
      case 2: opt = TCP_MAXSEG; break;
      case 0x10: opt = TCP_KEEPIDLE; break;  
      case 0x101: opt = TCP_KEEPINTVL; break;
      case 0x102: opt = TCP_KEEPCNT; break;
      case 0x106: case 0x200: case 0x201: {
        int type;
        socklen_t size = sizeof type;
        if (getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &size)) return Sys::fail(d::err(errno));
        if (type != SOCK_STREAM) return Sys::fail(d::EINVAL_);
        if (opt != 0x201) {
          if (!get) return Sys::fail(d::ENOPROTOOPT_);
          return tcp_info_option(fd, a, opt == 0x106);
        }
        
        int value;
        if (!get) {
          if (a[4] < sizeof value) return Sys::fail(d::EINVAL_);
          if (!copy_in(&value, a[3], sizeof value)) return Sys::fail(d::EFAULT_);
          if (value < 0) return Sys::fail(d::EINVAL_);
          return host(setsockopt(fd, level, TCP_NOTSENT_LOWAT, &value, sizeof value));
        }
        size = sizeof value;
        if (getsockopt(fd, level, TCP_NOTSENT_LOWAT, &value, &size)) return Sys::fail(d::err(errno));
        return option_result(a, value);
      }
      
      
      case 4: case 8: case 0x20: case 0x80: case 0x100: case 0x103: case 0x104: case 0x105:
        if (!get) return Sys::ok();
        policy = true;
        break;
      default: known = false; break;
    }
  } else if (level == IPPROTO_IPV6) {
    switch (opt) {
      case 4: opt = IPV6_UNICAST_HOPS; break;
      case 27: opt = IPV6_V6ONLY; break;
      case 36: opt = IPV6_TCLASS; break;
      case 62: case 125:  
        if (!get) return Sys::ok();
        policy = true;
        break;
      default: known = false; break;
    }
  } else {
    known = false;
  }
  if (!known) {
    
    
    
    ILOG(kMissing, "%ssockopt fd %d level %#x option %#x: refused", get ? "get" : "set", fd, darwin_level,
         darwin_opt);
    return Sys::fail(d::ENOPROTOOPT_);
  }
  if (uuid_policy) {
    constexpr socklen_t kUuidSize = 16;
    if (!get) {
      if (a[4] != kUuidSize) return Sys::fail(d::EINVAL_);
      if (!vm::range_in_guest(a[3], kUuidSize)) return Sys::fail(d::EFAULT_);
      return Sys::ok();
    }
    if (!vm::range_in_guest(a[4], sizeof(socklen_t))) return Sys::fail(d::EFAULT_);
    auto* len = gp<socklen_t>(a[4]);
    if (*len < kUuidSize) return Sys::fail(d::EINVAL_);
    if (!vm::range_in_guest(a[3], kUuidSize)) return Sys::fail(d::EFAULT_);
    memset(gp<void>(a[3]), 0, kUuidSize);
    *len = kUuidSize;
    return Sys::ok();
  }
  if (bytes_policy) {
    if (!get) {
      if (a[4] && !vm::range_in_guest(a[3], a[4])) return Sys::fail(d::EFAULT_);
      return Sys::ok();
    }
    if (!vm::range_in_guest(a[4], sizeof(socklen_t))) return Sys::fail(d::EFAULT_);
    *gp<socklen_t>(a[4]) = 0;
    return Sys::ok();
  }
  struct DarwinTimeval { int64_t sec; int32_t usec; int32_t pad; };
  static_assert(sizeof(DarwinTimeval) == 16);
  if (is_timeval) {
    if (!get) {
      if (a[4] != sizeof(DarwinTimeval)) return Sys::fail(d::EINVAL_);
      if (!vm::range_in_guest(a[3], sizeof(DarwinTimeval))) return Sys::fail(d::EFAULT_);
      DarwinTimeval dtv;
      memcpy(&dtv, gp<void>(a[3]), sizeof dtv);
      timeval ltv{dtv.sec, dtv.usec};
      return host(setsockopt(fd, level, opt, &ltv, sizeof ltv));
    }
    if (!vm::range_in_guest(a[4], sizeof(socklen_t))) return Sys::fail(d::EFAULT_);
    auto* len = gp<socklen_t>(a[4]);
    if (*len < sizeof(DarwinTimeval)) return Sys::fail(d::EINVAL_);
    if (!vm::range_in_guest(a[3], sizeof(DarwinTimeval))) return Sys::fail(d::EFAULT_);
    timeval ltv{};
    socklen_t llen = sizeof ltv;
    if (getsockopt(fd, level, opt, &ltv, &llen) < 0) return Sys::fail(d::err(errno));
    DarwinTimeval dtv{ltv.tv_sec, static_cast<int32_t>(ltv.tv_usec), 0};
    memcpy(gp<void>(a[3]), &dtv, sizeof dtv);
    *len = sizeof dtv;
    return Sys::ok();
  }
  if (!get) {
    if (a[4] && !vm::range_in_guest(a[3], a[4])) return Sys::fail(d::EFAULT_);
    return host(setsockopt(fd, level, opt, gp<void>(a[3]), a[4]));
  }
  if (!vm::range_in_guest(a[4], sizeof(socklen_t))) return Sys::fail(d::EFAULT_);
  auto* len = gp<socklen_t>(a[4]);
  if (out_if || nosigpipe || policy || (level == SOL_SOCKET && opt == SO_ERROR)) {
    if (!vm::range_in_guest(a[3], sizeof(int))) return Sys::fail(d::EFAULT_);
    if (*len < sizeof(int)) return Sys::fail(d::EINVAL_);
    int value = 0;
    *len = sizeof value;
    if (nosigpipe) {
      value = 1;
    } else if (policy) {
      value = 0;
    } else if (out_if) {
      sockaddr_storage peer{};
      socklen_t size = sizeof peer;
      if (!getpeername(fd, reinterpret_cast<sockaddr*>(&peer), &size)) value = kInterfaceIndex;
      else if (errno == ENOTCONN) {
        sockaddr_in local{}; socklen_t n=sizeof local;
        if (!getsockname(fd,reinterpret_cast<sockaddr*>(&local),&n) && local.sin_family==AF_INET && local.sin_addr.s_addr) value=kInterfaceIndex;
      } else return Sys::fail(d::err(errno));
    } else {
      if (getsockopt(fd, level, opt, &value, len) < 0) return Sys::fail(d::err(errno));
      if (value) value = d::err(value);
    }
    *gp<int>(a[3]) = value;
    return Sys::ok();
  }
  if (*len && !vm::range_in_guest(a[3], *len)) return Sys::fail(d::EFAULT_);
  return host(getsockopt(fd, level, opt, gp<void>(a[3]), len));
}

struct NecpClient {
  uint8_t id[16];
  bool read;
};
struct NecpFlow {
  uint8_t id[16], client[16];
};
struct NecpState {
  shm::Lock lock;
  std::atomic<size_t> nclients{0};
  size_t nflows = 0;
  bool signalled = false;
  bool up = false;
  uint32_t source = 0;    
  uint32_t dns_hash = 0;  
  NecpClient client[4096];
  NecpFlow flow[16384];
  std::span<NecpClient> clients() { return {client, nclients.load()}; }
  std::span<NecpFlow> flows() { return {flow, nflows}; }

  NecpClient* find(const uint8_t* id) {
    for (const auto& f : flows())
      if (!memcmp(f.id, id, 16)) { id = f.client; break; }
    for (auto& c : clients())
      if (!memcmp(c.id, id, 16)) return &c;
    return nullptr;
  }

  void sync(int fd) {
    auto all = clients();
    bool unread = std::any_of(all.begin(), all.end(), [](const auto& c) { return !c.read; });
    if (unread == signalled) return;
    uint64_t count = 1;
    ssize_t n;
    do {
      n = unread ? write(fd, &count, sizeof count) : read(fd, &count, sizeof count);
    } while (n < 0 && errno == EINTR);
    if (n == sizeof count || (n < 0 && errno == EAGAIN)) signalled = unread;
  }
};
struct NecpDescriptor {
  struct Fd {
    int number;
    bool clofork;
    bool fileport = false;
    bool operator==(int fd) const { return number == fd; }
  };
  struct Unmap {
    void operator()(NecpState* state) const { munmap(state, sizeof *state); }
  };
  std::vector<Fd> fds;
  std::unique_ptr<NecpState, Unmap> state;
};
std::mutex g_necp_lock;
std::vector<NecpDescriptor> g_necp;
std::atomic<bool> g_has_necp{false};
int g_route_source = -1;

NecpDescriptor* necp_descriptor(int fd) {
  for (auto& desc : g_necp)
    if (std::find(desc.fds.begin(), desc.fds.end(), fd) != desc.fds.end()) return &desc;
  return nullptr;
}





size_t read_host_dns4_list(uint32_t out[4]) {
  size_t n = 0;
  char dns_path[path::kMax + 32];
  snprintf(dns_path, sizeof dns_path, "%s/../network-dns", path::root());
  FILE* f = fopen(dns_path, "r");
  if (!f) return 0;
  char line[128];
  while (n < 4 && fgets(line, sizeof line, f)) {
    char ip[96];
    if (sscanf(line, " %95s", ip) != 1) continue;
    in_addr v4{};
    if (inet_pton(AF_INET, ip, &v4) != 1) continue;
    uint32_t h = ntohl(v4.s_addr);
    if (h == 0 || (h >> 24) == 127) continue;
    bool dup = false;
    for (size_t i = 0; i < n; ++i)
      if (out[i] == v4.s_addr) { dup = true; break; }
    if (!dup) out[n++] = v4.s_addr;
  }
  fclose(f);
  return n;
}

uint32_t host_dns4_hash() {
  uint32_t addrs[4] = {};
  size_t n = read_host_dns4_list(addrs);
  uint32_t h = 2166136261u ^ static_cast<uint32_t>(n);
  for (size_t i = 0; i < n; ++i) {
    h ^= addrs[i];
    h *= 16777619u;
  }
  return h;
}

void start_route_watch() {
  if (g_route_source >= 0) return;
  std::string home = std::string(path::root()) + "/..";
  int fd = -1;
  if (access((home + "/network-v4").c_str(), F_OK) == 0 ||
      access((home + "/network-dns").c_str(), F_OK) == 0) {
    fd = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
    if (fd >= 0 && inotify_add_watch(fd, home.c_str(), IN_MOVED_TO | IN_DELETE) < 0) {
      close(fd);
      fd = -1;
    }
  }
  if (kevent::watch_network(fd)) g_route_source = fd;
  else {
    if (fd >= 0) close(fd);
    ILOG(kMissing, "necp: cannot watch network changes");
  }
}

bool have_clients() {
  return std::any_of(g_necp.begin(), g_necp.end(), [](const auto& d) { return d.state->nclients != 0; });
}

void stop_unused_route_watch() {
  if (have_clients() || g_route_source < 0) return;
  close(g_route_source);
  g_route_source = -1;
}





constexpr uint64_t kRouteGraceTicks = 15ull * commpage::kFrequency;
uint64_t g_route_last_up = 0;      
uint32_t g_route_last_source = 0;  
bool g_route_seen_up = false;      

void refresh_route() {
  uint32_t source = net_ipv4_source();
  const uint64_t now = commpage::absolute_time();
  bool up = source != 0;
  if (up) {
    g_route_seen_up = true;
    g_route_last_up = now;
    g_route_last_source = source;
  } else if (g_route_seen_up) {
    const bool recent = now >= g_route_last_up && now - g_route_last_up < kRouteGraceTicks;
    ILOG(kMissing, "necp: no IPv4 route%s", recent ? ", seen recently: still up" : "");
    if (recent) {
      up = true;
      source = g_route_last_source;
    } else {
      g_route_seen_up = false;
      g_route_last_source = 0;
    }
  }
  for (auto& desc : g_necp) {
    auto& state = *desc.state;
    shm::Hold hold(state.lock);
    
    
    const uint32_t dns_hash = up ? host_dns4_hash() : 0;
    if (up == state.up && source == state.source && dns_hash == state.dns_hash) continue;
    state.up = up;
    state.source = source;
    state.dns_hash = dns_hash;
    for (auto& c : state.clients()) c.read = false;
    state.sync(desc.fds.front().number);
  }
}

Sys necp_open() {
  int fd = -1;
  bool was_open = false;
  {
    std::lock_guard<std::mutex> lock(g_necp_lock);
    fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (fd < 0) return host(fd);
    void* p = mmap(nullptr, sizeof(NecpState), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) {
      int error = errno;
      close(fd);
      return Sys::fail(d::err(error));
    }
    auto& desc = g_necp.emplace_back();
    desc.state.reset(new (p) NecpState);
    desc.fds.push_back({fd, true});
    was_open = g_has_necp.exchange(true, std::memory_order_acq_rel);
  }
  if (!was_open) kevent::wake_timers();
  return Sys::ok(static_cast<uint64_t>(fd));
}

size_t necp_result(const uint8_t* id, bool up, uint8_t* out) {
  size_t n = 0;
  auto put = [&](uint8_t type, const void* value, uint32_t length) {
    out[n] = type;
    memcpy(out + n + 1, &length, 4);
    memcpy(out + n + 5, value, length);
    n += 5 + length;
  };
  auto put32 = [&](uint8_t type, uint32_t value) { put(type, &value, 4); };
  put32(7, up ? 0x24u : 0u);
  put(1, id, 16);
  put32(2, 1);
  if (up) {
    put32(5, kInterfaceIndex);
    put32(10, 1500);
    const uint32_t iface[2] = {1, kInterfaceIndex};
    put(8, iface, sizeof iface);
  }
  return n;
}
constexpr size_t kNecpResultMax = 3 * 5 + 16 + 4 + 4 + 3 * 5 + 4 + 4 + 8;

Sys necp_action(const uint64_t* a) {
  const int fd = static_cast<int>(a[0]);
  std::lock_guard<std::mutex> lock(g_necp_lock);
  auto* owner = necp_descriptor(fd);
  if (!owner) return Sys::fail(fcntl(fd, F_GETFD) < 0 ? d::EBADF_ : d::err(ENODEV));
  auto* id = gp<uint8_t>(a[2]);
  auto* buf = gp<uint8_t>(a[4]);
  size_t size = a[5];
  if (a[3] && !vm::range_in_guest(a[2], a[3])) return Sys::fail(d::EFAULT_);
  if (size && !vm::range_in_guest(a[4], size)) return Sys::fail(d::EFAULT_);
  if (a[1] == 9) {
    struct Interface {
      char name[24];
      uint32_t index, generation, type, delegate, flags, mtu;
    };
    static_assert(sizeof(Interface) == 48);
    if (a[3] != 4 || size < sizeof(Interface)) return Sys::fail(d::EINVAL_);
    uint32_t req_index = 0;
    memcpy(&req_index, id, sizeof req_index);
    Interface iface{};
    if (req_index == kInterfaceIndex) iface = {"en0", kInterfaceIndex, 1, net_functional_type(), 0, 0x1400, 1500};
    else if (req_index == 1) iface = {"lo0", 1, 1, 1, 0, 0, 16384};
    else return Sys::fail(d::ENOENT_);
    memset(buf, 0, size);
    memcpy(buf, &iface, sizeof iface);
    return Sys::ok();
  }
  const uint64_t action = a[1];
  const bool copy = action == 4 || action == 16 || action == 26;
  static constexpr uint8_t wildcard[16]{};
  if (copy && a[2] && a[3] != 16) return Sys::fail(d::ERANGE_);
  if (!copy && a[3] != 16) return Sys::fail(d::EINVAL_);
  const uint8_t* want = a[2] ? id : wildcard;

  auto& state = *owner->state;
  if (action == 1) {
    if (!size) return Sys::fail(d::EINVAL_);
    start_route_watch();
    refresh_route();
  } else if (copy && (action == 4 || g_route_source < 0)) {
    refresh_route();
  }
  shm::Hold hold(state.lock);
  auto clients = state.clients();
  auto flows = state.flows();
  Sys result = Sys::ok();
  switch (action) {
    case 1: {
      if (clients.size() == std::size(state.client)) return Sys::fail(d::ENOMEM_);
      NecpClient c{};
      if (!fill_random(c.id, 16)) return Sys::fail(d::EIO_);
      c.id[9] &= ~1;
      memcpy(id, c.id, 16);
      state.client[clients.size()] = c;
      state.nclients = clients.size() + 1;
      break;
    }
    case 2:
      state.nflows = std::remove_if(flows.begin(), flows.end(),
          [&](const auto& f) { return !memcmp(f.client, id, 16); }) - flows.begin();
      state.nclients = std::remove_if(clients.begin(), clients.end(),
          [&](const auto& c) { return !memcmp(c.id, id, 16); }) - clients.begin();
      stop_unused_route_watch();
      break;
    case 18:
      state.nflows = std::remove_if(flows.begin(), flows.end(),
          [&](const auto& f) { return !memcmp(f.id, id, 16); }) - flows.begin();
      break;
    case 4: case 16: case 26: {
      if (!size || !a[4]) return Sys::fail(d::EINVAL_);
      NecpClient* c = nullptr;
      if (!memcmp(want, wildcard, 16)) {
        for (auto& x : clients)
          if (!x.read) { c = &x; break; }
      } else {
        c = state.find(want);
      }
      if (!c) return Sys::fail(d::ENOENT_);
      if (action != 4 && c->read) return Sys::ok();
      uint8_t out[kNecpResultMax];
      size_t n = necp_result(c->id, state.up, out);
      if (size < n) {
        if (action == 26) c->read = true;
        state.sync(fd);
        return Sys::fail(d::EINVAL_);
      }
      memcpy(buf, out, n);
      c->read = true;
      result = Sys::ok(n);
      break;
    }
    case 17: {
      if (size < 36) return Sys::fail(d::EINVAL_);
      auto* client = state.find(id);
      if (!client) return Sys::fail(d::ENOENT_);
      if (flows.size() == std::size(state.flow)) return Sys::fail(d::ENOMEM_);
      if (!fill_random(buf + 16, 16)) return Sys::fail(d::EIO_);
      buf[25] |= 1;
      NecpFlow f{};
      memcpy(f.id, buf + 16, 16);
      memcpy(f.client, client->id, 16);
      state.flow[state.nflows++] = f;
      break;
    }
    default: return Sys::fail(d::ENOTSUP_);
  }
  state.sync(fd);
  return result;
}
void resolve4_linux_dns(const char* name, size_t name_len, uint8_t* out, size_t cap, size_t* len) {
  if (name_len && name[name_len - 1] == '.') --name_len;
  if (cap < 4 || name_len == 0 || name_len > 253) return;
  char host[256];
  memcpy(host, name, name_len);
  host[name_len] = 0;
  in_addr literal{};
  if (inet_pton(AF_INET, host, &literal) == 1) {
    memcpy(out, &literal, 4);
    *len = 4;
    return;
  }

  struct Nameserver {
    sockaddr_storage addr{};
    socklen_t len = 0;
    int family = AF_UNSPEC;
  };
  Nameserver servers[4];
  int nservers = 0;
  auto add_server = [&](const char* ip_in) {
    if (nservers >= 4) return;
    char ip[96];
    snprintf(ip, sizeof ip, "%s", ip_in);
    in_addr v4{};
    if (inet_pton(AF_INET, ip, &v4) == 1) {
      auto* sa = reinterpret_cast<sockaddr_in*>(&servers[nservers].addr);
      sa->sin_family = AF_INET;
      sa->sin_port = htons(53);
      sa->sin_addr = v4;
      servers[nservers].len = sizeof(sockaddr_in);
      servers[nservers].family = AF_INET;
      ++nservers;
      return;
    }
    uint32_t scope = 0;
    if (char* pct = strchr(ip, '%')) {
      *pct = 0;
      scope = if_nametoindex(pct + 1);
      if (!scope) return;
    }
    in6_addr v6{};
    if (inet_pton(AF_INET6, ip, &v6) == 1) {
      auto* sa6 = reinterpret_cast<sockaddr_in6*>(&servers[nservers].addr);
      sa6->sin6_family = AF_INET6;
      sa6->sin6_port = htons(53);
      sa6->sin6_addr = v6;
      sa6->sin6_scope_id = scope;
      servers[nservers].len = sizeof(sockaddr_in6);
      servers[nservers].family = AF_INET6;
      ++nservers;
    }
  };
  char dns_path[path::kMax + 32];
  snprintf(dns_path, sizeof dns_path, "%s/../network-dns", path::root());
  if (FILE* f = fopen(dns_path, "r")) {
    char line[128];
    while (nservers < 4 && fgets(line, sizeof line, f)) {
      char ip[96];
      if (sscanf(line, " %95s", ip) == 1) add_server(ip);
    }
    fclose(f);
  } else if (errno == ENOENT) {
    if (FILE* f = fopen("/etc/resolv.conf", "r")) {
      char line[256];
      while (nservers < 4 && fgets(line, sizeof line, f)) {
        char ip[96];
        if (sscanf(line, " nameserver %95s", ip) != 1) continue;
        add_server(ip);
      }
      fclose(f);
    }
  }
  if (nservers == 0) return;

  uint8_t pkt[512];
  uint16_t txid = 0;
  if (!fill_random(reinterpret_cast<uint8_t*>(&txid), sizeof txid)) return;
  memset(pkt, 0, 12);
  pkt[0] = static_cast<uint8_t>(txid >> 8);
  pkt[1] = static_cast<uint8_t>(txid & 0xff);
  pkt[2] = 0x01;
  pkt[5] = 0x01;
  size_t qlen = 12;
  const char* p = host;
  while (*p) {
    const char* dot = strchr(p, '.');
    size_t l = dot ? static_cast<size_t>(dot - p) : strlen(p);
    if (l == 0) { if (!dot) break; p = dot + 1; continue; }
    if (l > 63 || qlen + 1 + l + 5 > sizeof pkt) return;
    pkt[qlen++] = static_cast<uint8_t>(l);
    memcpy(pkt + qlen, p, l);
    qlen += l;
    if (!dot) break;
    p = dot + 1;
  }
  pkt[qlen++] = 0;
  pkt[qlen++] = 0; pkt[qlen++] = 1;
  pkt[qlen++] = 0; pkt[qlen++] = 1;

  auto skip_name = [](const uint8_t* buf, size_t blen, size_t off) -> size_t {
    for (int hops = 0; hops < 64 && off < blen; ++hops) {
      uint8_t b = buf[off];
      if (b == 0) return off + 1;
      if ((b & 0xc0) == 0xc0) return (off + 2 <= blen) ? off + 2 : blen + 1;
      off += 1 + b;
    }
    return blen + 1;
  };

  auto question_matches = [&](const uint8_t* resp, size_t rlen) -> bool {
    if (rlen < qlen) return false;
    size_t off = 12;
    while (off < qlen - 4) {
      uint8_t lbl = pkt[off];
      if (resp[off] != lbl) return false;
      ++off;
      if (lbl == 0) break;
      if (off + lbl > qlen - 4) return false;
      for (uint8_t k = 0; k < lbl; ++k) {
        if (tolower(static_cast<unsigned char>(resp[off + k])) !=
            tolower(static_cast<unsigned char>(pkt[off + k])))
          return false;
      }
      off += lbl;
    }
    return off == qlen - 4 && memcmp(resp + off, pkt + off, 4) == 0;
  };

  for (int s = 0; s < nservers && *len == 0; ++s) {
    int fd = socket(servers[s].family, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) continue;
    timeval tv{3, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    uint8_t resp[512];
    ssize_t r = -1;
    if (connect(fd, reinterpret_cast<const sockaddr*>(&servers[s].addr), servers[s].len) == 0 &&
        send(fd, pkt, qlen, MSG_NOSIGNAL) == static_cast<ssize_t>(qlen)) {
      r = recv(fd, resp, sizeof resp, 0);
    }
    close(fd);
    if (r < 12) continue;
    size_t rlen = static_cast<size_t>(r);
    if (resp[0] != pkt[0] || resp[1] != pkt[1]) continue;
    if ((resp[2] & 0x80) == 0) continue;
    if ((resp[2] & 0x78) != 0) continue;
    if ((resp[2] & 0x02) != 0) continue;
    if ((resp[3] & 0x0f) != 0) continue;
    uint16_t qd = static_cast<uint16_t>((resp[4] << 8) | resp[5]);
    uint16_t an = static_cast<uint16_t>((resp[6] << 8) | resp[7]);
    if (qd != 1 || !question_matches(resp, rlen)) continue;
    size_t off = qlen;
    for (uint16_t i = 0; i < an && off < rlen && *len + 4 <= cap; ++i) {
      off = skip_name(resp, rlen, off);
      if (off + 10 > rlen) break;
      uint16_t rtype = static_cast<uint16_t>((resp[off] << 8) | resp[off + 1]);
      uint16_t rclass = static_cast<uint16_t>((resp[off + 2] << 8) | resp[off + 3]);
      uint16_t rdlen = static_cast<uint16_t>((resp[off + 8] << 8) | resp[off + 9]);
      off += 10;
      if (off + rdlen > rlen) break;
      if (rtype == 1 && rclass == 1 && rdlen == 4) {
        memcpy(out + *len, resp + off, 4);
        *len += 4;
      }
      off += rdlen;
    }
  }
}
}

bool net_loopback(const sockaddr_storage& addr) { return loopback(addr); }

bool net_route_fd(int fd) {
  if (!g_has_routes) return false;
  sockaddr_un local{}, peer{};
  socklen_t len = sizeof local, n = sizeof peer;
  return getsockname(fd, reinterpret_cast<sockaddr*>(&local), &len) == 0 &&
         local.sun_family == AF_UNIX && len > offsetof(sockaddr_un, sun_path) + 1 &&
         len <= sizeof local && !local.sun_path[0] &&
         getpeername(fd, reinterpret_cast<sockaddr*>(&peer), &n) == 0 && n == len &&
         !memcmp(&local, &peer, len);
}

Sys net_dgram_write(int fd, iovec* iov, int count) {
  msghdr msg{};
  msg.msg_iov = iov;
  msg.msg_iovlen = count;
  constexpr int flags = MSG_DONTWAIT | MSG_NOSIGNAL;
  long r = sendmsg(fd, &msg, flags);
  if (r < 0 && net_lo_reconnect(fd)) r = sendmsg(fd, &msg, flags);
  return sent(true, r);
}

bool necp_has_route_watch() { return g_has_necp.load(std::memory_order_acquire); }



void necp_route_tick() {
  if (!g_has_necp) return;
  std::lock_guard<std::mutex> lock(g_necp_lock);
  if (have_clients()) refresh_route();
  else stop_unused_route_watch();
}

void necp_route_event() {
  std::lock_guard<std::mutex> lock(g_necp_lock);
  if (g_route_source < 0) return;
  alignas(inotify_event) char buf[4096];
  ssize_t n = read(g_route_source, buf, sizeof buf);
  for (ssize_t pos = 0; pos < n;) {
    const auto* e = reinterpret_cast<const inotify_event*>(buf + pos);
    if ((e->mask & IN_Q_OVERFLOW) ||
        (e->len && (!strcmp(e->name, "network-v4") || !strcmp(e->name, "network-dns")))) {
      refresh_route();
      break;
    }
    pos += sizeof(*e) + e->len;
  }
}

bool net_ctl_fd(int fd) {
  if (!g_has_nstat.load(std::memory_order_acquire) || fd < 0) return false;
  std::lock_guard<std::mutex> lock(g_ctl_lock);
  for (const auto& s : g_ctl_sockets)
    if (s.fd == fd && s.ctl_id == kNstatCtlId) return true;
  return false;
}

Sys net_ctl_write(int fd, const void* buf, size_t len) {
  if (len > 65536) return Sys::fail(d::EINVAL_);
  if (!buf && len) return Sys::fail(d::EFAULT_);
  std::lock_guard<std::mutex> lock(g_ctl_lock);
  for (auto& s : g_ctl_sockets) {
    if (s.fd == fd && s.ctl_id == kNstatCtlId) {
      ntstat::handle_message(s, static_cast<const uint8_t*>(buf), len);
      return Sys::ok(len);
    }
  }
  return Sys::fail(d::EBADF_);
}

bool net_is_internal_fd(int fd) {
  if (fd < 0) return false;
  {
    std::lock_guard<std::mutex> lock(g_necp_lock);
    if (fd == g_route_source) return true;
  }
  std::lock_guard<std::mutex> lock(g_ctl_lock);
  for (const auto& s : g_ctl_sockets)
    if (s.peer == fd) return true;
  return false;
}

void net_fd_closed(int fd) {
  set_inert_ctl(fd, false);
  ctl_close(fd);
  if (fd >= 0 && fd < kInertBits) {
    int peer = wifi_peer[fd].exchange(0);
    if (peer) close(abs(peer));
  }
  ::idroid::wifi::on_fd_closed(fd);
  if (!g_has_necp) return;
  std::lock_guard<std::mutex> lock(g_necp_lock);
  if (fd == g_route_source) {
    g_route_source = -1;
    start_route_watch();
    return;
  }
  auto* desc = necp_descriptor(fd);
  if (!desc) return;
  std::erase(desc->fds, fd);
  if (desc->fds.empty()) {
    std::erase_if(g_necp, [](const auto& d) { return d.fds.empty(); });
    stop_unused_route_watch();
    g_has_necp = !g_necp.empty();
  }
}

void necp_duplicated(int from, int to, bool clofork, bool fileport) {
  if (!g_has_necp || from == to) return;
  std::lock_guard<std::mutex> lock(g_necp_lock);
  if (auto* desc = necp_descriptor(from)) desc->fds.push_back({to, clofork, fileport});
}

int necp_clofork(int fd, int flags) {
  if (!g_has_necp) return 0;
  std::lock_guard<std::mutex> lock(g_necp_lock);
  for (auto& desc : g_necp) {
    for (auto& f : desc.fds) {
      if (f.number != fd) continue;
      if (flags >= 0) f.clofork = flags & 2;
      return f.clofork ? 2 : 0;
    }
  }
  return 0;
}

void necp_before_fork() { g_necp_lock.lock(); g_ctl_lock.lock(); }
void necp_after_fork() { g_ctl_lock.unlock(); g_necp_lock.unlock(); }

void necp_reset(NecpReset how) {
  {
    std::lock_guard<std::mutex> lock(g_ctl_lock);
    if (how == NecpReset::Exec || how == NecpReset::Fork) {
      for (const auto& s : g_ctl_sockets)
        if (s.peer >= 0) close(s.peer);
      g_ctl_sockets.clear();
      g_has_nstat.store(false, std::memory_order_release);
    }
  }
  if (!g_has_necp) return;
  std::lock_guard<std::mutex> lock(g_necp_lock);
  if (g_route_source >= 0) close(g_route_source);
  g_route_source = -1;
  std::vector<int> closing;
  for (auto& desc : g_necp) {
    std::erase_if(desc.fds, [&](const auto& f) {
      if (f.fileport) return how != NecpReset::Exec;
      bool drop = how == NecpReset::Exec ? (fcntl(f.number, F_GETFD) & FD_CLOEXEC) : f.clofork;
      if (!drop) return false;
      closing.push_back(f.number);
      return true;
    });
  }
  std::erase_if(g_necp, [](const auto& d) { return d.fds.empty(); });
  g_has_necp = !g_necp.empty();
  if (how != NecpReset::Spawn && have_clients()) {
    start_route_watch();
    refresh_route();
  }
  for (int fd : closing) close(fd);
}

void wifi_subscribe(int fd, bool enabled) {
  if (fd < 0 || fd >= kInertBits) return;
  int peer = wifi_peer[fd];
  if (peer) wifi_peer[fd].compare_exchange_strong(peer, enabled ? abs(peer) : -abs(peer));
}

void wifi_scan_done() {
  static std::atomic<unsigned> serial{};
  struct Event {
    uint32_t size, vendor, cls, sub, id, code;
    char name[16];
    uint32_t message, length, status;
  } event{sizeof(Event), 1, 6, 1, ++serial, 10, "en0", 10, 4, 0};
  for (auto& entry : wifi_peer) {
    int peer = entry.load();
    if (peer <= 0) continue;
    int copy = fcntl(peer, F_DUPFD_CLOEXEC, 900);
    if (copy < 0) continue;
    if (entry.load() == peer) send(copy, &event, sizeof event, MSG_NOSIGNAL | MSG_DONTWAIT);
    close(copy);
  }
}

int net_lo_closing(int fd) { return g_has_loopback ? lo_bound_port(fd) : -1; }

bool net_lo_reconnect(int fd) {
  int error = errno;
  if (error != ECONNREFUSED && error != ENOTCONN) return false;
  int own = g_has_loopback ? lo_bound_port(fd) : -1;
  int port = own < 0 ? 0 : g_lo_peers[own].load();
  if (!port) {
    errno = error;
    return false;
  }
  LoDir dir;
  sockaddr_un un{};
  socklen_t len = 0;
  if (lo_name(static_cast<uint32_t>(port), &un, &len, dir) && connect(fd, reinterpret_cast<sockaddr*>(&un), len) == 0)
    return true;
  errno = ECONNREFUSED;
  return false;
}

void net_lo_closed(int port) {
  LoDir dir;
  sockaddr_un un{};
  socklen_t len = 0;
  if (port >= 0 && lo_name(static_cast<uint32_t>(port), &un, &len, dir) && lo_stale(un, len)) unlink(un.sun_path);
}



Sys dns4(const uint64_t* a) {
  if (a[4]) return Sys::fail(d::EPERM_);
  if (!a[3]) return a[2] ? Sys::fail(d::EFAULT_) : Sys::ok();
  uint32_t addrs[4] = {};
  uint64_t bytes = static_cast<uint64_t>(read_host_dns4_list(addrs)) * sizeof(uint32_t);
  if (!a[2]) return copy_out(a[3], &bytes, sizeof bytes) ? Sys::ok() : Sys::fail(d::EFAULT_);
  uint64_t cap = 0;
  if (!copy_in(&cap, a[3], sizeof cap)) return Sys::fail(d::EFAULT_);
  uint64_t n = std::min(cap, bytes);
  if (n && !copy_out(a[2], addrs, n)) return Sys::fail(d::EFAULT_);
  if (!copy_out(a[3], &bytes, sizeof bytes)) return Sys::fail(d::EFAULT_);
  return cap < bytes ? Sys::fail(d::ENOMEM_) : Sys::ok();
}




bool query_dnsproxyd_stream(int fd, const char* name, size_t name_len, uint8_t* stage,
                            size_t stage_cap, size_t* out_len) {
  char query[320];
  int n = snprintf(query, sizeof query, "getaddrinfo %.*s ^ 0 2 1 6 0", static_cast<int>(name_len), name) + 1;
  if (n <= 0 || static_cast<size_t>(n) > sizeof query) return false;
  auto recv_exact = [&](void* dst_buf, size_t want) -> bool {
    auto* p = static_cast<uint8_t*>(dst_buf);
    size_t got = 0;
    while (got < want) {
      ssize_t r = recv(fd, p + got, want - got, 0);
      if (r < 0 && errno == EINTR) continue;
      if (r <= 0) return false;
      got += static_cast<size_t>(r);
    }
    return true;
  };
  auto discard_exact = [&](size_t want) -> bool {
    uint8_t scratch[128];
    while (want > 0) {
      size_t chunk = std::min(want, sizeof scratch);
      if (!recv_exact(scratch, chunk)) return false;
      want -= chunk;
    }
    return true;
  };
  char status[4];
  if (send(fd, query, n, MSG_NOSIGNAL) != n || !recv_exact(status, 4) || memcmp(status, "222", 4) != 0)
    return false;
  uint32_t present = 0;
  while (recv_exact(&present, sizeof present) && present) {
    uint32_t header[5] = {};
    if (!recv_exact(header, sizeof header)) break;
    uint32_t addr_len = ntohl(header[4]);
    if (addr_len > 1024) break;
    sockaddr_storage sa{};
    size_t copy_n = std::min<size_t>(addr_len, sizeof sa);
    if (copy_n && !recv_exact(&sa, copy_n)) break;
    if (addr_len > copy_n && !discard_exact(addr_len - copy_n)) break;
    uint32_t canon_be = 0;
    if (!recv_exact(&canon_be, sizeof canon_be)) break;
    uint32_t canon_len = ntohl(canon_be);
    if (canon_len > 1024 || (canon_len && !discard_exact(canon_len))) break;
    if (addr_len >= sizeof(sockaddr_in) && sa.ss_family == AF_INET && *out_len + 4 <= stage_cap) {
      memcpy(stage + *out_len, &reinterpret_cast<const sockaddr_in*>(&sa)->sin_addr, 4);
      *out_len += 4;
    }
  }
  return true;
}




Sys resolve4(const uint64_t* a) {
  if (!a[5] || a[5] > 254) return Sys::fail(d::EINVAL_);
  char name[256] = {};
  size_t cap = 0;
  if (!copy_in(name, a[4], a[5]) || !copy_in(&cap, a[3], sizeof cap))
    return Sys::fail(d::EFAULT_);
  for (size_t i = 0; i < a[5]; ++i)
    if (static_cast<unsigned char>(name[i]) <= ' ' || name[i] == '"' || name[i] == '\\')
      return Sys::fail(d::EINVAL_);
  size_t out_len = 0;
  if (!copy_out(a[3], &out_len, sizeof out_len)) return Sys::fail(d::EFAULT_);
  if (!cap) return Sys::ok();
  if (!vm::range_in_guest(a[2], cap)) return Sys::fail(d::EFAULT_);

  
  char trimmed[256] = {};
  size_t tlen = a[5];
  if (tlen && name[tlen - 1] == '.') --tlen;
  if (tlen > 0 && tlen < sizeof trimmed) {
    memcpy(trimmed, name, tlen);
    in_addr literal{};
    if (inet_pton(AF_INET, trimmed, &literal) == 1) {
      if (cap >= 4) {
        out_len = 4;
        if (!copy_out(a[2], &literal, 4) || !copy_out(a[3], &out_len, sizeof out_len))
          return Sys::fail(d::EFAULT_);
      }
      return Sys::ok();
    }
  }

  uint8_t stage[256] = {};
  const size_t stage_cap = std::min<size_t>(cap, sizeof stage);
  int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) return Sys::fail(d::err(errno));
  timeval tv{5, 0};
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
  sockaddr_un server{AF_UNIX, "/dev/socket/dnsproxyd"};
  bool used_android_dns = false;
  if (connect(fd, reinterpret_cast<sockaddr*>(&server), sizeof server) == 0) {
    used_android_dns = true;
    query_dnsproxyd_stream(fd, name, a[5], stage, stage_cap, &out_len);
  }
  close(fd);
  if (!used_android_dns) {
    resolve4_linux_dns(name, a[5], stage, stage_cap, &out_len);
  }
  if (out_len && !copy_out(a[2], stage, out_len)) return Sys::fail(d::EFAULT_);
  if (!copy_out(a[3], &out_len, sizeof out_len)) return Sys::fail(d::EFAULT_);
  return Sys::ok();
}

bool net_call(int n, const uint64_t* a, Sys* out) {
  int fd = a[0];
  switch (n) {
    case B_socket: *out = open_socket(a[0], a[1], a[2]); return true;
    case B_socketpair: {
      if (!vm::range_in_guest(a[3], sizeof(int[2]))) { *out = Sys::fail(d::EFAULT_); return true; }
      int pair[2];
      int domain = a[0] == 1 ? AF_UNIX : int(a[0]);
      *out = host(socketpair(domain, a[1], a[2], pair));
      if (!out->err) {
        set_inert_ctl(pair[0], false);
        set_inert_ctl(pair[1], false);
        memcpy(gp<void>(a[3]), pair, sizeof pair);
      }
      return true;
    }
    case B_connectx: {
      struct Endpoints {
        uint32_t srcif;
        uint64_t src;
        uint32_t src_len;
        uint64_t dst;
        uint32_t dst_len;
      };
      if (!vm::range_in_guest(a[1], sizeof(Endpoints))) { *out = Sys::fail(d::EFAULT_); return true; }
      if (a[6] && !vm::range_in_guest(a[6], sizeof(size_t))) { *out = Sys::fail(d::EFAULT_); return true; }
      if (a[7] && !vm::range_in_guest(a[7], sizeof(uint32_t))) { *out = Sys::fail(d::EFAULT_); return true; }
      Endpoints ep;
      memcpy(&ep, gp<void>(a[1]), sizeof ep);
      if ((ep.srcif && ep.srcif != kInterfaceIndex) || a[5]) { *out = Sys::fail(d::ENOTSUP_); return true; }
      Address dst, src;
      int e = dst.read(ep.dst, ep.dst_len);
      if (!e && global_ipv6_unreachable(fd, dst.ptr()))
        e = d::err(ENETUNREACH);
      
      
      if (!e && dst.storage.ss_family == AF_INET &&
          reinterpret_cast<sockaddr_in*>(dst.ptr())->sin_port == htons(443) &&
          std::string_view(g_exe_path).ends_with("/com.apple.WebKit.Networking")) {
        int type;
        socklen_t length = sizeof type;
        if (!getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &length) && type == SOCK_DGRAM)
          e = d::err(ENETUNREACH);
      }
      if (!e && ep.src) {
        e = src.read(ep.src, ep.src_len, true);
        bool done = false;
        if (!e) e = lo_route(fd, src, true, &done);
        if (!e && !done && bind(fd, src.ptr(), src.len) < 0) e = d::err(errno);
      }
      bool done;
      if (!e) e = lo_route(fd, dst, false, &done);
      *out = e ? Sys::fail(e) : lo_connected(fd, dst, connect_socket(fd, dst));
      if (!out->err || out->err == d::EINPROGRESS_) {
        if (a[6]) *gp<size_t>(a[6]) = 0;
        if (a[7]) *gp<uint32_t>(a[7]) = 1;
      }
      return true;
    }
    case B_bind: case B_connect: case B_connect_nocancel: {
      Address addr;
      int e = addr.read(a[1], a[2], n == B_bind);
      if (e == d::EAFNOSUPPORT_ && n != B_bind && gp<uint8_t>(a[1])[1] == 32) {
        if (a[2] >= 8 && vm::range_in_guest(a[1], 8)) {
          uint32_t ctl_id = 0;
          memcpy(&ctl_id, gp<uint8_t>(a[1]) + 4, 4);
          ctl_connect(fd, ctl_id);
        }
        kevent::socket_connecting(fd);
        *out = Sys::ok();  
      } else if (e) *out = Sys::fail(e);
      else {
        bool done = false;
        if ((e = lo_route(fd, addr, n == B_bind, &done))) *out = Sys::fail(e);
        else if (done) *out = Sys::ok();
        else *out = n == B_bind ? host(bind(fd, addr.ptr(), addr.len)) : lo_connected(fd, addr, connect_socket(fd, addr));
      }
      return true;
    }
    case B_getsockname: case B_getpeername: case B_recvfrom: case B_recvfrom_nocancel: {
      bool recv = n == B_recvfrom || n == B_recvfrom_nocancel;
      uint64_t dst = a[recv ? 4 : 1], len = a[recv ? 5 : 2];
      if ((!recv || dst) && (!vm::range_in_guest(len, 4) ||
          !vm::range_in_guest(dst, std::min(*gp<uint32_t>(len), kAddressMax)))) {
        *out = Sys::fail(d::EFAULT_);
        return true;
      }
      Address addr;
      ssize_t r;
      if (recv) {
        auto receive = [&] {
          return recvfrom(fd, gp<void>(a[1]), a[2], message_flags(a[3]),
                          dst ? addr.ptr() : nullptr, dst ? &addr.len : nullptr);
        };
        r = receive();
        if (r < 0 && errno == EFAULT && memobj::prepare_write(a[1], a[2])) r = receive();
      } else {
        r = n == B_getpeername ? getpeername(fd, addr.ptr(), &addr.len)
                              : getsockname(fd, addr.ptr(), &addr.len);
      }
      if (r >= 0 && dst) addr.write(gp<void>(dst), gp<uint32_t>(len));
      *out = host(r);
      return true;
    }
    case B_sendto: case B_sendto_nocancel: {
      if (net_ctl_fd(fd)) {
        if (a[2] > 65536) { *out = Sys::fail(d::EINVAL_); return true; }
        if (a[2] && !vm::range_in_guest(a[1], a[2])) { *out = Sys::fail(d::EFAULT_); return true; }
        *out = net_ctl_write(fd, gp<void>(a[1]), a[2]);
        return true;
      }
      if (torch::is_inherited_writable(fd)) {
        *out = Sys::fail(d::EPERM_);
        return true;
      }
      Address addr;
      int e = a[4] ? addr.read(a[4], a[5]) : 0;
      bool done;
      if (!e && a[4]) {
        e = lo_route(fd, addr, false, &done);
        if (!e && !lo_routed(addr) && global_ipv6_unreachable(fd, addr.ptr()))
          e = d::err(ENETUNREACH);
      }
      bool dgram = !e && local_dgram(fd);
      int sflags = MSG_NOSIGNAL | message_flags(a[3]) | (is_inert_ctl(fd) || dgram ? MSG_DONTWAIT : 0);
      auto send = [&] {
        return sendto(fd, gp<void>(a[1]), a[2], sflags, a[4] ? addr.ptr() : nullptr, a[4] ? addr.len : 0);
      };
      long r = e ? -1 : send();
      if (!e && r < 0 && !a[4] && net_lo_reconnect(fd)) r = send();
      *out = e ? Sys::fail(e) : lo_sent(addr, dgram, r, a[2]);
      return true;
    }
    case B_sendmsg: case B_sendmsg_nocancel: case B_recvmsg: case B_recvmsg_nocancel: {
      const bool recv = n == B_recvmsg || n == B_recvmsg_nocancel;
      if (!recv && torch::is_inherited_writable(fd)) {
        *out = Sys::fail(d::EPERM_);
        return true;
      }
      *out = socket_message(fd, a[1], message_flags(a[2]), recv);
      return true;
    }
    case B_recvmsg_x: case B_sendmsg_x: {
      
      
      
      constexpr uint64_t kSize = 56;
      const bool receive = n == B_recvmsg_x;
      if (!receive && torch::is_inherited_writable(fd)) {
        *out = Sys::fail(d::EPERM_);
        return true;
      }
      uint64_t count = std::min<uint64_t>(a[2], 256);
      if (!count || !vm::range_in_guest(a[1], count * kSize)) {
        *out = Sys::fail(count ? d::EFAULT_ : d::EINVAL_);
        return true;
      }
      int flags = message_flags(a[3]);
      uint64_t done = 0;
      for (; done < count; ++done) {
        uint64_t m = a[1] + done * kSize;
        Sys r = socket_message(fd, m, done ? flags | MSG_DONTWAIT : flags, receive);
        if (r.err) {
          if (!done) *out = r;
          break;
        }
        if (!copy_out(m + 48, &r.v0, sizeof r.v0)) {
          if (!done) *out = Sys::fail(d::EFAULT_);
          break;
        }
      }
      if (done) *out = Sys::ok(done);
      return true;
    }
    case B_listen:
      *out = listen_socket(fd, static_cast<int>(a[1]));
      if (!out->err) kevent::socket_ready(fd);
      return true;
    case B_accept: case B_accept_nocancel: *out = accept_socket(fd, a[1], a[2]); return true;
    case B_shutdown: *out = host(shutdown(fd, a[1])); return true;
    case B_getsockopt: case B_setsockopt:
      *out = socket_option(fd, a, n == B_getsockopt);
      return true;
    case B_necp_open: *out = necp_open(); return true;
    case B_necp_client_action: *out = necp_action(a); return true;
    default: return false;
  }
}
}
