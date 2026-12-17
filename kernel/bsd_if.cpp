// SPDX-License-Identifier: GPL-3.0-or-later

#include <arpa/inet.h>
#include <cerrno>
#include <ifaddrs.h>
#include <linux/rtnetlink.h>
#include <net/if.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "darwin.h"
#include "log.h"
#include "network_link.h"
#include "path.h"
#include "proc.h"
#include "trap.h"
#include "wifi_ioctl.h"

namespace idroid { extern char g_exe_path[1024]; }
#include "wifi.h"

namespace idroid::trap {
void wifi_subscribe(int fd, bool enabled);
void wifi_scan_done();
namespace {
namespace d = idroid::darwin;

bool wifi_enabled() {
  const char* enabled = getenv("IDROID_WIFI");
  return enabled && !strcmp(enabled, "1");
}

Sys wireless_ioctl(uint32_t cmd, uint64_t arg) {
  uint8_t raw[48]{};
  unsigned size = (cmd >> 16) & 0x1fff;
  if (!copy_in(raw, arg, size)) return Sys::fail(d::EFAULT_);
  if (memcmp(raw, "en0", 4)) return Sys::fail(d::ENXIO_);
  constexpr uint8_t extension[8]{};
  unsigned offset = size == 48 && !memcmp(raw + 16, extension, sizeof extension) ? 24 : 16;
  wifi::Query req;
  memcpy(&req, raw + offset, sizeof req);
  const bool get = (cmd & 255) == 201;
  bool trusted = !strcmp(g_exe_path, "/usr/sbin/wifid") || !strcmp(g_exe_path, "/usr/libexec/wifid");
  wifi::Reply result;
  static thread_local uint8_t scan[4096];
  static thread_local unsigned count, cursor, cached_cursor;
  unsigned& position = req.selector == 390 ? cached_cursor : cursor;
  static thread_local time_t lease;
  const auto now = time(nullptr);
  const bool refresh = trusted && ((req.selector == 11 && (!cursor || now < lease || now - lease > 18))
                                    || (!get && (req.selector == 10 || req.selector == 86)));
  const bool snapshot = trusted && get && (req.selector == 27 || req.selector == 254 || req.selector == 103 || req.selector == 390);
  uint8_t observed[4096];
  unsigned observed_count = 0;
  auto link = snapshot ? wlan_state(&observed, &observed_count)
                       : refresh ? wlan_state(&scan, &count) : wlan_state();
  if (req.selector == 51) {
    const char* region = getenv("IDROID_WIFI_COUNTRY");
    if (region && strlen(region) == 2) memcpy(link.country, region, 2);
  }
  if (refresh) { cursor = 0; lease = now; }
  if (trusted && ((!get && (req.selector == 10 || req.selector == 86)) || (get && req.selector == 390 && observed_count <= 1))) {
    char file[path::kMax + 32];
    snprintf(file, sizeof file, "%s/../wlan-refresh", path::root());
    int fd = open(file, O_CREAT|O_TRUNC|O_NOFOLLOW|O_CLOEXEC|O_WRONLY|O_NONBLOCK, 0600);
    if (fd >= 0) close(fd);
  }
  unsigned next = position;
  int error = get ? wifi::query(req, link, trusted, result, snapshot ? observed : scan,
                                snapshot ? observed_count : count, &next,
                                snapshot ? observed + 64 * observed_count : scan + 64 * count)
                  : wifi::set(req, trusted, scan, count, &next);
  if (!error && result.length && !copy_out(req.buffer, result.payload, result.length)) error = d::EFAULT_;
  if (!error && get) {
    uint32_t value = result.length ? result.length : result.scalar;
    if (!copy_out(arg + offset + (result.length ? 8 : 4), &value, sizeof value)) error = d::EFAULT_;
  }
  if (!error) position = next;
  if (!error && !get && (req.selector == 10 || req.selector == 86)) wifi_scan_done();
  if (error == d::EIO_ && (req.selector == 390 || req.selector == 11)) {
    position = 0;
    if (req.selector == 390) error = d::ENOENT_;
  }
  static std::atomic<unsigned> counts[2048]{};
  if (log_on(Log::kMissing) && counts[(get ? 0 : 1024) + (req.selector % 1024)].fetch_add(1, std::memory_order_relaxed) < 4)
    logf("wifi-ioctl %s cmd=%#x off=%u op=%u len=%u daemon=%d err=%d", get ? "get" : "set", cmd, offset,
         req.selector, req.length, trusted, error);
  return error ? Sys::fail(error) : Sys::ok();
}

struct NetIfInfo {
  uint32_t addr = 0, mask = 0, gateway = 0;
  bool has_default = false;
  NetworkLink link{};
  int flags() const { return addr ? 0x8863 : 0x8822; }

  void classify_legacy_link() {
    if ((link.flags & 4) || !addr || !wifi_enabled()) return;
    const auto wlan = wlan_state();
    if (!wlan.connected || wlan.ipv4 != addr) return;
    if (link.index() && wlan.index != link.index()) return;
    link.flags |= 6;
  }
};

int en0_flags(const NetIfInfo& info) {
  bool up = info.addr != 0;
  if (!up && ::idroid::wifi::enabled()) up = ::idroid::wifi::powered();
  return up ? 0x8863 : 0x8822;
}

uint32_t gateway_to(uint32_t dest, uint32_t src, bool& routed) {
  int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE);
  if (fd < 0) return 0;
  struct Request {
    nlmsghdr hdr;
    rtmsg rt;
    struct { rtattr attr; uint32_t addr; } dst, from;
  } req{};
  req.hdr.nlmsg_len = sizeof req;
  req.hdr.nlmsg_type = RTM_GETROUTE;
  req.hdr.nlmsg_flags = NLM_F_REQUEST;
  req.rt.rtm_family = AF_INET;
  req.rt.rtm_src_len = req.rt.rtm_dst_len = 32;
  req.dst = {{sizeof req.dst, RTA_DST}, dest};
  req.from = {{sizeof req.from, RTA_SRC}, src};
  sockaddr_nl kernel{};
  kernel.nl_family = AF_NETLINK;
  timeval timeout{0, 50000};
  alignas(nlmsghdr) uint8_t buf[4096];
  ssize_t n = -1;
  if (!setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout) &&
      sendto(fd, &req, sizeof req, 0, reinterpret_cast<sockaddr*>(&kernel), sizeof kernel) == sizeof req)
    n = recv(fd, buf, sizeof buf, 0);
  close(fd);
  auto* h = reinterpret_cast<nlmsghdr*>(buf);
  if (n < static_cast<ssize_t>(NLMSG_LENGTH(sizeof(rtmsg))) || h->nlmsg_type != RTM_NEWROUTE ||
      h->nlmsg_len > n || h->nlmsg_len < NLMSG_LENGTH(sizeof(rtmsg))) return 0;
  if (reinterpret_cast<rtmsg*>(NLMSG_DATA(h))->rtm_type != RTN_UNICAST) return 0;
  routed = true;
  int len = static_cast<int>(RTM_PAYLOAD(h));
  for (auto* a = RTM_RTA(NLMSG_DATA(h)); RTA_OK(a, len); a = RTA_NEXT(a, len)) {
    if (a->rta_type == RTA_GATEWAY && RTA_PAYLOAD(a) == 4) {
      uint32_t gw;
      memcpy(&gw, RTA_DATA(a), sizeof gw);
      return gw;
    }
  }
  return 0;
}

uint32_t ipv4_source(uint32_t destination) {
  int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  if (fd < 0) return 0;
  sockaddr_in dest{}, src{};
  dest.sin_family = AF_INET;
  dest.sin_port = htons(80);
  dest.sin_addr.s_addr = destination;
  socklen_t len = sizeof src;
  bool ok = !connect(fd, reinterpret_cast<sockaddr*>(&dest), sizeof dest) &&
            !getsockname(fd, reinterpret_cast<sockaddr*>(&src), &len);
  close(fd);
  return ok ? src.sin_addr.s_addr : 0;
}

NetIfInfo net_if_info() {
  NetIfInfo info;
  const uint32_t dest = htonl(0xc0000201);
  info.addr = ipv4_source(dest);
  if (!info.addr) return info;

  char file[path::kMax + 32];
  snprintf(file, sizeof file, "%s/../network-v4", path::root());
  if (FILE* f = fopen(file, "rb")) {
    uint32_t entry[4];
    while (fread(entry, sizeof entry, 1, f) == 1) {
      if (entry[0] != info.addr) continue;
      info.mask = entry[1];
      info.gateway = entry[2];
      info.link.flags = ntohl(entry[3]);
      info.has_default = info.link.routed();
      fclose(f);
      info.classify_legacy_link();
      return info;
    }
    fclose(f);
  }
  bool found = false;
  ifaddrs* list = nullptr;
  if (!getifaddrs(&list)) {
    for (auto* i = list; i; i = i->ifa_next) {
      if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !i->ifa_netmask ||
          reinterpret_cast<sockaddr_in*>(i->ifa_addr)->sin_addr.s_addr != info.addr) continue;
      found = true;
      info.mask = reinterpret_cast<sockaddr_in*>(i->ifa_netmask)->sin_addr.s_addr;
      break;
    }
    freeifaddrs(list);
  }
  if (!found) return {};
  info.gateway = gateway_to(dest, info.addr, info.has_default);
  info.classify_legacy_link();
  return info;
}

Sys read_blob(const void* data, uint64_t len, uint64_t oldp, uint64_t oldlenp) {
  if (!oldlenp) return oldp ? Sys::fail(d::EFAULT_) : Sys::ok();
  uint64_t cap = 0;
  if (oldp && !copy_in(&cap, oldlenp, sizeof cap)) return Sys::fail(d::EFAULT_);
  if (!copy_out(oldlenp, &len, sizeof len)) return Sys::fail(d::EFAULT_);
  if (oldp && cap < len) return Sys::fail(d::ENOMEM_);
  if (oldp && len && !copy_out(oldp, data, len)) return Sys::fail(d::EFAULT_);
  return Sys::ok();
}

void put_sin(uint8_t* dst, uint32_t ip) {
  memset(dst, 0, 16);
  dst[0] = 16;
  dst[1] = 2;
  memcpy(dst + 4, &ip, 4);
}

constexpr uint16_t kEn0Index = 4;

struct In6Addr {
  uint8_t addr[16], mask[16];
};

std::vector<In6Addr> en0_ipv6() {
  std::vector<In6Addr> found;
  const uint32_t host = net_guest_ifindex_to_host(kEn0Index);
  char name[IF_NAMESIZE];
  if (host <= 1 || !if_indextoname(host, name)) return found;
  ifaddrs* list = nullptr;
  if (getifaddrs(&list)) return found;
  for (auto* i = list; i; i = i->ifa_next) {
    if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET6 || !i->ifa_netmask || strcmp(i->ifa_name, name))
      continue;
    In6Addr a;
    memcpy(a.addr, &reinterpret_cast<sockaddr_in6*>(i->ifa_addr)->sin6_addr, 16);
    memcpy(a.mask, &reinterpret_cast<sockaddr_in6*>(i->ifa_netmask)->sin6_addr, 16);
    found.push_back(a);
  }
  freeifaddrs(list);
  return found;
}

void put_sin6(uint8_t* dst, const uint8_t* addr, uint32_t scope) {
  memset(dst, 0, 28);
  dst[0] = 28;
  dst[1] = 30;
  memcpy(dst + 8, addr, 16);
  memcpy(dst + 24, &scope, 4);
}
void interface_stats(uint8_t* data, bool wide, bool loopback) {
  auto& io = proc::transfers();
  uint64_t ipkts = (loopback ? io.lo_packets_in : io.packets_in).load(std::memory_order_relaxed);
  uint64_t opkts = (loopback ? io.lo_packets_out : io.packets_out).load(std::memory_order_relaxed);
  uint64_t ibytes = (loopback ? io.lo_received : io.received).load(std::memory_order_relaxed);
  uint64_t obytes = (loopback ? io.lo_sent : io.sent).load(std::memory_order_relaxed);
  if (wide) {
    memcpy(data + 24, &ipkts, 8);
    memcpy(data + 40, &opkts, 8);
    memcpy(data + 64, &ibytes, 8);
    memcpy(data + 72, &obytes, 8);
  } else {
    uint32_t ip32 = static_cast<uint32_t>(ipkts);
    uint32_t op32 = static_cast<uint32_t>(opkts);
    uint32_t ib32 = static_cast<uint32_t>(ibytes);
    uint32_t ob32 = static_cast<uint32_t>(obytes);
    memcpy(data + 20, &ip32, 4);
    memcpy(data + 28, &op32, 4);
    memcpy(data + 40, &ib32, 4);
    memcpy(data + 44, &ob32, 4);
  }
}

Sys net_rt_iflist(int af, int op, int idx_filter, uint64_t oldp, uint64_t oldlenp) {
  if (!oldlenp) return oldp ? Sys::fail(d::EFAULT_) : Sys::ok();
  const NetIfInfo info = net_if_info();
  static constexpr uint8_t kEn0Mac[6] = {0x02, 0xd2, 0x7a, 0x00, 0x00, 0x01};
  const std::vector<In6Addr> en0_v6 = (af == 0 || af == 30) ? en0_ipv6() : std::vector<In6Addr>{};

  std::vector<uint8_t> out;
  out.reserve(512);
  auto append_if = [&](uint16_t index, const char* ifname, uint8_t iftype, int32_t flags,
                       uint32_t mtu, const uint8_t* mac, uint8_t mac_len, bool has_ipv4,
                       uint32_t ip_be, uint32_t mask_be, bool has_brd) {
    if (idx_filter && idx_filter != index) return;
    const bool v2 = (op == 6);
    const size_t hdr_len = v2 ? 160 : 112;
    const size_t sdl_len = 24;
    const size_t msg_len = hdr_len + sdl_len;
    size_t base = out.size();
    out.resize(base + msg_len, 0);
    uint8_t* m = out.data() + base;
    uint16_t msglen16 = static_cast<uint16_t>(msg_len);
    memcpy(m + 0, &msglen16, 2);
    m[2] = 5;
    m[3] = v2 ? 0x12 : 0x0e;
    int32_t addrs = 0x10;
    memcpy(m + 4, &addrs, 4);
    memcpy(m + 8, &flags, 4);
    memcpy(m + 12, &index, 2);
    uint8_t* id = m + (v2 ? 32 : 16);
    id[0] = iftype;
    id[3] = mac_len;
    id[4] = mac_len ? 14 : 0;
    memcpy(id + 8, &mtu, 4);
    if (index == 1 || index == 4) interface_stats(id, v2, index == 1);
    uint8_t* sdl = m + hdr_len;
    size_t nlen = strlen(ifname);
    sdl[0] = static_cast<uint8_t>(sdl_len);
    sdl[1] = 18;
    memcpy(sdl + 2, &index, 2);
    sdl[4] = iftype;
    sdl[5] = static_cast<uint8_t>(nlen);
    sdl[6] = mac_len;
    sdl[7] = 0;
    memcpy(sdl + 8, ifname, nlen);
    if (mac && mac_len) memcpy(sdl + 8 + nlen, mac, mac_len);

    if (has_ipv4 && (af == 0 || af == 2)) {
      constexpr size_t amsg_len = 20 + 3 * 16;
      size_t abase = out.size();
      out.resize(abase + amsg_len, 0);
      uint8_t* a = out.data() + abase;
      uint16_t alen16 = static_cast<uint16_t>(amsg_len);
      memcpy(a + 0, &alen16, 2);
      a[2] = 5;
      a[3] = 0x0c;
      int32_t aaddrs = 0x04 | 0x20 | 0x80;
      memcpy(a + 4, &aaddrs, 4);
      int32_t aflags = 0;
      memcpy(a + 8, &aflags, 4);
      memcpy(a + 12, &index, 2);
      put_sin(a + 20, mask_be);
      put_sin(a + 36, ip_be);
      put_sin(a + 52, has_brd ? ip_be | ~mask_be : ip_be);
    }
    if (index == kEn0Index && (af == 0 || af == 30)) {
      for (const auto& v6 : en0_v6) {
        constexpr size_t amsg_len = 20 + 2 * 28;
        size_t abase = out.size();
        out.resize(abase + amsg_len, 0);
        uint8_t* a = out.data() + abase;
        uint16_t alen16 = static_cast<uint16_t>(amsg_len);
        memcpy(a + 0, &alen16, 2);
        a[2] = 5;
        a[3] = 0x0c;
        int32_t aaddrs = 0x04 | 0x20;
        memcpy(a + 4, &aaddrs, 4);
        memcpy(a + 12, &index, 2);
        put_sin6(a + 20, v6.mask, 0);
        put_sin6(a + 48, v6.addr, v6.addr[0] == 0xfe && (v6.addr[1] & 0xc0) == 0x80 ? kEn0Index : 0);
      }
    }
  };

  append_if(1, "lo0", 0x18 , 0x8049, 16384, nullptr, 0, true,
            htonl(0x7f000001u), htonl(0xff000000u), false);
  append_if(4, "en0", 0x06 , en0_flags(info), 1500, kEn0Mac, 6,
            info.addr != 0, info.addr, info.mask, info.mask != UINT32_MAX);

  return read_blob(out.data(), out.size(), oldp, oldlenp);
}

Sys net_rt_dump(int af, int op, int flags_arg, uint64_t oldp, uint64_t oldlenp) {
  if (!oldlenp) return oldp ? Sys::fail(d::EFAULT_) : Sys::ok();
  const NetIfInfo info = net_if_info();
  std::vector<uint8_t> out;
  const int32_t flags = 0x1 | 0x40 | 0x800 | (info.gateway ? 0x2 : 0);
  const bool want_flags = (op != 2 && op != 10) || (flags & flags_arg) != 0;
  if (want_flags && info.addr && info.has_default && (af == 0 || af == 2)) {
    const bool v2 = (op == 7);
    constexpr size_t kHdrLen = 92;
    const size_t gwlen = info.gateway ? 16 : 20;
    out.resize(kHdrLen + 16 + gwlen + 16, 0);
    uint8_t* m = out.data();
    uint16_t msglen16 = static_cast<uint16_t>(out.size());
    memcpy(m + 0, &msglen16, 2);
    m[2] = 5;
    m[3] = v2 ? 0x14 : 0x04;
    uint16_t idx = 4;
    memcpy(m + 4, &idx, 2);
    memcpy(m + 8, &flags, 4);
    int32_t addrs = 0x1 | 0x2 | 0x4;
    memcpy(m + 12, &addrs, 4);
    if (v2) {
      int32_t refcnt = 1;
      memcpy(m + 16, &refcnt, 4);
    }
    put_sin(m + kHdrLen + 0, 0);
    uint8_t* gw = m + kHdrLen + 16;
    if (info.gateway) {
      put_sin(gw, info.gateway);
    } else {
      gw[0] = static_cast<uint8_t>(gwlen);
      gw[1] = 18;
      memcpy(gw + 2, &idx, 2);
      gw[4] = 6;
    }
    put_sin(gw + gwlen, 0);
  }
  return read_blob(out.data(), out.size(), oldp, oldlenp);
}

Sys net_if_mib(const int* name, unsigned n, uint64_t oldp, uint64_t oldlenp) {
  if (!oldlenp) return oldp ? Sys::fail(d::EFAULT_) : Sys::ok();
  if (n < 5 || name[2] != 0) return Sys::fail(d::ENOENT_);
  if (n == 5 && name[3] == 1 && name[4] == 1) {
    int32_t ifcount = 4;
    return read_blob(&ifcount, sizeof ifcount, oldp, oldlenp);
  }
  const NetIfInfo info = net_if_info();
  auto append_mib = [&](std::vector<uint8_t>& dst, int idx) {
    constexpr size_t kSize = 180;
    size_t base = dst.size();
    dst.resize(base + kSize, 0);
    uint8_t* p = dst.data() + base;
    const char* ifn = (idx == 1) ? "lo0" : "en0";
    memcpy(p, ifn, strlen(ifn));
    uint32_t flags = (idx == 1) ? 0x8049u : static_cast<uint32_t>(en0_flags(info));
    memcpy(p + 20, &flags, 4);
    uint8_t* d = p + 52;
    d[0] = (idx == 1) ? 0x18 : 0x06;
    d[3] = (idx == 1) ? 0 : 6;
    d[4] = (idx == 1) ? 0 : 14;
    uint32_t mtu = (idx == 1) ? 16384u : 1500u;
    memcpy(d + 8, &mtu, 4);
    if (idx == 1 || idx == 4) interface_stats(d, true, idx == 1);
  };
  if (n == 6 && name[3] == 2 && name[5] == 1) {
    if (name[4] != 1 && name[4] != 4) return Sys::fail(d::ENOENT_);
    std::vector<uint8_t> out;
    append_mib(out, name[4]);
    return read_blob(out.data(), out.size(), oldp, oldlenp);
  }
  if (n == 6 && name[3] == 3 && name[4] == 0 && name[5] == 1) {
    std::vector<uint8_t> out;
    append_mib(out, 1);
    append_mib(out, 4);
    return read_blob(out.data(), out.size(), oldp, oldlenp);
  }
  return Sys::fail(d::ENOENT_);
}

}

uint32_t net_ipv4_source() { return ipv4_source(htonl(0xc0000201)); }

Sys net_mib(const int* name, unsigned n, uint64_t oldp, uint64_t oldlenp) {
  if (n == 6 && name[1] == 17 && name[2] == 0) {
    int af = name[3], op = name[4], arg = name[5];
    if (op == 3 || op == 6) return net_rt_iflist(af, op, arg, oldp, oldlenp);
    if (op == 1 || op == 2 || op == 7 || op == 10) return net_rt_dump(af, op, arg, oldp, oldlenp);
  }
  if (n >= 5 && name[1] == 18) return net_if_mib(name, n, oldp, oldlenp);
  return Sys::fail(d::ENOENT_);
}

Sys net_route_write(int fd, uint64_t buf, size_t len) {
  if (len < 92 || len > UINT16_MAX) return Sys::fail(d::EINVAL_);
  std::vector<uint8_t> packet(len);
  if (!copy_in(packet.data(), buf, len)) return Sys::fail(d::EFAULT_);
  uint16_t size;
  memcpy(&size, packet.data(), 2);
  if (size != len || packet[2] != 5) return Sys::fail(d::EINVAL_);
  packet[8] |= 0x40;
  int32_t pid = proc::self_pid();
  memcpy(packet.data() + 16, &pid, 4);
  memset(packet.data() + 24, 0, 4);
  ssize_t n = send(fd, packet.data(), len, MSG_DONTWAIT | MSG_NOSIGNAL);
  return n < 0 ? Sys::fail(d::err(errno)) : Sys::ok(n);
}

Sys interface_list(uint64_t arg) {
  struct __attribute__((packed)) IfConf { int32_t size; uint64_t buf; } conf;
  static_assert(sizeof conf == 12);
  if (!copy_in(&conf, arg, sizeof conf)) return Sys::fail(d::EFAULT_);
  if (conf.size < 0) return Sys::fail(d::EINVAL_);
  NetIfInfo en = net_if_info();
  uint8_t entries[2][32] = {};
  memcpy(entries[0], "lo0", 3);
  put_sin(entries[0] + 16, htonl(0x7f000001));
  memcpy(entries[1], "en0", 3);
  put_sin(entries[1] + 16, en.addr);
  int32_t len = en.addr ? 64 : 32;
  if (conf.buf) {
    len = std::min(len, conf.size / 32 * 32);
    if (len && !copy_out(conf.buf, entries, len)) return Sys::fail(d::EFAULT_);
  }
  return copy_out(arg, &len, sizeof len) ? Sys::ok() : Sys::fail(d::EFAULT_);
}

uint32_t net_host_index(uint32_t guest) {
  if (guest == 1) return if_nametoindex("lo");
  if (guest != 4) return 0;
  auto info = net_if_info();
  if (!info.addr) return 0;
  if (info.link.index()) return info.link.index();
  ifaddrs* list = nullptr;
  if (getifaddrs(&list)) return 0;
  uint32_t index = 0;
  for (auto* i = list; i; i = i->ifa_next) {
    if (i->ifa_addr && i->ifa_addr->sa_family == AF_INET &&
        reinterpret_cast<sockaddr_in*>(i->ifa_addr)->sin_addr.s_addr == info.addr) {
      index = if_nametoindex(i->ifa_name);
      break;
    }
  }
  freeifaddrs(list);
  return index;
}

uint32_t net_guest_index(uint32_t host_index) {
  if (!host_index) return 0;
  if (host_index == net_host_index(1)) return 1;
  return host_index == net_host_index(4) ? 4 : 0;
}

uint32_t net_functional_type() { return net_if_info().link.functional(); }

bool net_loopback(const sockaddr_storage& addr);

Sys connection_info(int fd, uint64_t arg) {
  struct Request {
    uint32_t cid, flags, index;
    int32_t error;
    uint64_t src;
    uint32_t src_len, pad;
    uint64_t dst;
    uint32_t dst_len, aux_type;
    uint64_t aux;
    uint32_t aux_len, pad2;
  } req;
  static_assert(sizeof req == 64);
  if (!copy_in(&req, arg, sizeof req)) return Sys::fail(d::EFAULT_);
  sockaddr_storage src{}, dst{};
  socklen_t slen = sizeof src, dlen = sizeof dst;
  if (getsockname(fd, reinterpret_cast<sockaddr*>(&src), &slen)) return Sys::fail(d::err(errno));
  if (src.ss_family != AF_INET && src.ss_family != AF_INET6) return Sys::fail(d::ENOTSUP_);
  if (getpeername(fd, reinterpret_cast<sockaddr*>(&dst), &dlen)) return Sys::fail(d::err(errno));
  pollfd pending{fd, 0, 0};
  if (poll(&pending, 1, 0) < 0) return Sys::fail(d::err(errno));
  if (pending.revents & POLLERR) return Sys::fail(d::ENOTSUP_);
  req.flags = 0x2 | 0x80;
  req.index = net_loopback(dst) ? 1 : 4;
  req.error = 0;
  req.aux_type = req.aux_len = 0;
  auto address = [](sockaddr_storage& sa, socklen_t size, uint64_t ptr, uint32_t& len) {
    if (sa.ss_family == AF_INET6) {
      auto& scope = reinterpret_cast<sockaddr_in6&>(sa).sin6_scope_id;
      scope = net_guest_index(scope);
    }
    auto* bytes = reinterpret_cast<uint8_t*>(&sa);
    uint8_t family = sa.ss_family == AF_INET ? 2 : 30;
    bytes[0] = static_cast<uint8_t>(size);
    bytes[1] = family;
    if (ptr && len && !copy_out(ptr, bytes, std::min(size, len))) return false;
    len = size;
    return true;
  };
  if (!address(src, slen, req.src, req.src_len) || !address(dst, dlen, req.dst, req.dst_len) ||
      !copy_out(arg, &req, sizeof req)) return Sys::fail(d::EFAULT_);
  return Sys::ok();
}

bool net_en0_ipv4(uint32_t* addr, uint32_t* mask) {
  NetIfInfo info = net_if_info();
  if (addr) *addr = info.addr;
  if (mask) *mask = info.mask;
  return info.addr != 0;
}

bool net_ioctl(int fd, uint32_t cmd, uint64_t arg, Sys* out) {
  if (cmd == 0x800c6502u && wifi_enabled() && !strcmp(g_exe_path, "/usr/sbin/wifid")) {
    uint32_t filter[3]{};
    if (!copy_in(filter, arg, sizeof filter)) { *out = Sys::fail(d::EFAULT_); return true; }
    wifi_subscribe(fd, filter[0] == 1 && filter[1] == 6 && filter[2] == 1);
    if (log_on(Log::kMissing))
      logf("wifi-filter fd=%d vendor=%u class=%u subclass=%u", fd, filter[0], filter[1], filter[2]);
  }
  if (cmd == 0xc0407398u) {
    *out = connection_info(fd, arg);
    return true;
  }
  if ((cmd & 0xff00u) != ('i' << 8)) return false;
  int type;
  socklen_t size = sizeof type;
  if (getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &size)) {
    *out = Sys::fail(d::err(errno));
    return true;
  }
  if (cmd == 0xc00c6924u) {
    *out = interface_list(arg);
    return true;
  }
  if (wifi::wireless_cmd(cmd) && wifi_enabled()) {
    *out = wireless_ioctl(cmd, arg);
    return true;
  }
  char name[17] = {};
  if (!copy_in(name, arg, 16)) { *out = Sys::fail(d::EFAULT_); return true; }
  bool lo = !strcmp(name, "lo0");
  if (!lo && strcmp(name, "en0")) { *out = Sys::fail(d::ENXIO_); return true; }
  auto answer = [&](const auto& v) {
    *out = copy_out(arg + 16, &v, sizeof v) ? Sys::ok() : Sys::fail(d::EFAULT_);
    return true;
  };
  int32_t mtu = lo ? 16384 : 1500;
  switch (cmd) {
    case 0xc0206911u:
      return answer(static_cast<int16_t>(lo ? 0x8049 : en0_flags(net_if_info())));
    case 0xc0206922u: {
      if (!lo) { *out = Sys::fail(d::EADDRNOTAVAIL_); return true; }
      uint8_t sa[16];
      put_sin(sa, htonl(0x7f000001));
      return answer(sa);
    }
    case 0xc030694cu: {
      struct NdInfo {
        uint32_t link_mtu, max_mtu, base_reachable, reachable, retrans, flags;
        int32_t recalc;
        uint8_t hop_limit, received_ra, collisions, pad;
      };
      static_assert(sizeof(NdInfo) == 32);
      uint32_t link = static_cast<uint32_t>(mtu);
      return answer(NdInfo{link, link, 30000, 30000, 1000, 1, 0, 64, 0, 0, 0});
    }
    case 0xc1206949u: return answer(int32_t{0});
    case 0xc0206950u:
    case 0xc0206926u:
    case 0xc0206928u:
    case 0xc080696eu:
    case 0xc0806982u: {
      uint8_t request[128];
      *out = copy_in(request, arg, (cmd >> 16) & 0x1fff) ? Sys::ok() : Sys::fail(d::EFAULT_);
      return true;
    }
    case 0xc0206921u:
    case 0xc0206923u:
    case 0xc0206925u: {
      NetIfInfo info = lo ? NetIfInfo{htonl(0x7f000001), htonl(0xff000000), 0} : net_if_info();
      if (!info.addr || (lo && cmd == 0xc0206923u)) {
        *out = Sys::fail(d::EADDRNOTAVAIL_);
        return true;
      }
      uint8_t sa[16];
      put_sin(sa, cmd == 0xc0206925u ? info.mask : cmd == 0xc0206923u ? info.addr | ~info.mask : info.addr);
      return answer(sa);
    }
    case 0xc0206933u: return answer(mtu);
    case 0xc0206944u: {
      int32_t devmtu[] = {mtu, 68, mtu};
      return answer(devmtu);
    }
    case 0xc020695bu:
    case 0xc020698eu: return answer(uint64_t{0});
    case 0xc020698au: return answer(lo || net_if_info().addr ? 100 : -2);
    case 0xc02069d9u: return answer(uint64_t{1});
    case 0xc02069a0u: return answer(uint32_t{0});
    case 0xc020699fu: {
      uint32_t kind[] = {lo ? 24u : 6u, lo ? 1u : 2u, !lo && (wifi_enabled() || net_if_info().link.wifi() || ::idroid::wifi::enabled()) ? 3u : 0u};
      return answer(kind);
    }
    case 0xc02069adu: return answer(lo ? 1u : net_functional_type());
    case 0xc02c6938u:
    case 0xc02c6948u: {
      if (lo) { *out = Sys::fail(d::ENXIO_); return true; }
      int32_t count;
      uint64_t list;
      if (!copy_in(&count, arg + 32, 4) || !copy_in(&list, arg + 36, 8)) {
        *out = Sys::fail(d::EFAULT_);
        return true;
      }
      const auto info = net_if_info();
      int32_t media = (wifi_enabled() || info.link.wifi() || ::idroid::wifi::enabled()) ? 0x80 : 0x20;
      if (count > 0 && list && !copy_out(list, &media, sizeof media)) {
        *out = Sys::fail(d::EFAULT_);
        return true;
      }
      bool up = wifi_enabled() ? wlan_state().connected : (info.addr != 0 || (::idroid::wifi::enabled() && ::idroid::wifi::associated()));
      int32_t result[] = {media, 0, up ? 3 : 1, up ? media : 0, 1};
      return answer(result);
    }
    default: return false;
  }
}
}
