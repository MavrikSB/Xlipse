

#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>

#include "../../kernel/gen/trap_names.inc"
#include "../../kernel/commpage.h"
#include "../../kernel/darwin.h"
#include "../../kernel/identity.h"
#include "../../kernel/path.h"
#include "../../kernel/proc.h"
#include "../../kernel/trap.h"
#include "../../kernel/vm.h"

static std::string test_root = "/";
static uint32_t route_addr;
static int route_source = -1;
static uint64_t mock_time = 1000;

namespace idroid {
char g_exe_path[1024] = "/data/local/tmp/idroid/socktest";
uint32_t g_log_mask = 0;
void logf(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc(10, stderr);
}
[[noreturn]] void fatal(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  abort();
}
namespace path {
const char* root() { return test_root.c_str(); }
const char* shm_dir() { return "/unused"; }
size_t root_len() { return 1; }
int resolve(const char* guest, bool, char* host_out, char*, const char*, bool) {
  snprintf(host_out, kMax, "%s", guest);
  return 0;
}
}
namespace memobj {
bool prepare_write(uint64_t, uint64_t) { return false; }
}
namespace kevent {
bool watch_network(int fd) {
  route_source = fd;
  return true;
}
void wake_timers() {}
void socket_waiting(int) {}
void socket_ready(int) {}
void socket_connecting(int) {}
void fd_replaced(int) {}
}
namespace torch {
bool is_inherited_writable(int) { return false; }
bool is_writable_fd(int) { return false; }
}
namespace wifi {
bool enabled() { return false; }
int open_kev_socket() { return -1; }
void on_fd_closed(int) {}
}
namespace commpage {
uint64_t absolute_time() { return mock_time; }
}
namespace identity {
bool ios() { return false; }
}
namespace proc {
Cred& cred() {
  static Cred c{};
  return c;
}
int32_t self_pid() { return 10; }
int32_t guest_pid_of(int32_t host_pid) { return host_pid == getpid() ? self_pid() : -1; }
uint64_t start_abstime_of(int32_t) { return 500; }
int snapshot_net(NetSnapshot* out, int max_out) {
  if (!out || max_out < 1) return 0;
  NetSnapshot s{};
  s.pid = 42;
  s.uid = 501;
  snprintf(s.comm, sizeof s.comm, "demo");
  s.tcp_rx_bytes = 2048;
  s.tcp_tx_bytes = 512;
  s.tcp_rx_packets = 2;
  s.tcp_tx_packets = 1;
  out[0] = s;
  return 1;
}
}
}

namespace idroid::trap {
bool net_call(int n, const uint64_t* a, Sys* out);
uint32_t dns_scope_id(const char* zone);
uint32_t net_ipv4_source() { return route_addr; }
bool copy_in(void* dst, uint64_t src, size_t n) {
  if (!vm::range_in_guest(src, n)) return false;
  memcpy(dst, reinterpret_cast<void*>(src), n);
  return true;
}
bool copy_out(uint64_t dst, const void* src, size_t n) {
  if (!vm::range_in_guest(dst, n)) return false;
  memcpy(reinterpret_cast<void*>(dst), src, n);
  return true;
}
}

using namespace idroid;
using namespace idroid::gen;

static uint8_t* gmem;
static uint64_t G(size_t off) { return reinterpret_cast<uint64_t>(gmem + off); }
template <typename T>
static T* P(size_t off) { return reinterpret_cast<T*>(gmem + off); }

constexpr size_t kLen = 256, kAddr = 512, kPeer = 1024, kData = 1536;
static int failures;

static void check(const char* what, bool ok) {
  printf("%s: %s\n", what, ok ? "ok" : "FAILED");
  if (!ok) ++failures;
}

static bool guest_map() {
#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif
  const uint64_t hints[] = {vm::kGuestLo, vm::kGuestLo + (1ull << 32), vm::kGuestLo + (1ull << 33)};
  for (uint64_t hint : hints) {
    void* p = mmap(reinterpret_cast<void*>(hint), 1 << 20, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (p != MAP_FAILED) {
      gmem = static_cast<uint8_t*>(p);
      return true;
    }
  }
  perror("mmap guest memory");
  return false;
}

static trap::Sys call(int n, std::initializer_list<uint64_t> args) {
  uint64_t a[8] = {};
  size_t i = 0;
  for (uint64_t v : args) a[i++] = v;
  trap::Sys r;
  if (!trap::net_call(n, a, &r)) return trap::Sys::fail(-1);
  return r;
}

static void darwin_in(size_t off, uint16_t port, uint32_t addr) {
  uint8_t* p = gmem + off;
  memset(p, 0, 16);
  p[0] = 16;
  p[1] = 2;
  memcpy(p + 2, &port, 2);
  memcpy(p + 4, &addr, 4);
}

static bool readable(int fd, int ms = 0) {
  pollfd p{fd, POLLIN, 0};
  return poll(&p, 1, ms) == 1 && (p.revents & POLLIN);
}

static bool publish_route(bool up, uint32_t addr = 0x0a000001) {
  std::string file = test_root + "/../network-v4";
  std::string tmp = file + ".tmp";
  int fd = open(tmp.c_str(), O_CREAT | O_WRONLY | O_TRUNC, 0600);
  if (fd < 0) return false;
  close(fd);
  route_addr = up ? addr : 0;
  if (rename(tmp.c_str(), file.c_str())) return false;
  if (route_source < 0) return true;
  if (!readable(route_source, 1000)) return false;
  trap::necp_route_event();
  return true;
}

static void necp_monitor() {
  const char* tmp = getenv("TMPDIR");
  if (!tmp || !*tmp) tmp = access("/data/local/tmp", W_OK) == 0 ? "/data/local/tmp" : "/tmp";
  char dir[4096];
  snprintf(dir, sizeof dir, "%s/idroid-necp-XXXXXX", tmp);
  if (!mkdtemp(dir)) { check("NECP temporary directory", false); return; }
  test_root = std::string(dir) + "/root";
  check("NECP offline network", mkdir(test_root.c_str(), 0700) == 0 && publish_route(false));
  const uint8_t params[] = {250, 4, 0, 0, 0, 0, 0, 0, 0};
  memcpy(gmem + kData, params, sizeof params);
  auto add = [](int fd) {
    return !call(B_necp_client_action, {uint64_t(fd), 1, G(kAddr), 16, G(kData), 9}).err;
  };
  auto consume = [](int fd, bool up) {
    memset(gmem + kPeer, 0, 16);
    auto result = call(B_necp_client_action, {uint64_t(fd), 16, G(kPeer), 16, G(2048), 256});
    uint32_t flags = 0;
    memcpy(&flags, gmem + 2053, 4);

    return !result.err && result.v0 >= 9 && gmem[2048] == 7 &&
           !!(flags & 0x20) == up && !!(flags & 0x100000) == up;
  };
  auto a = call(B_necp_open, {}), b = call(B_necp_open, {});
  int first = int(a.v0), second = int(b.v0);
  check("NECP clients on two descriptors", !a.err && !b.err && add(first) && add(first) && add(second));
  check("NECP initial results drained", consume(first, false) && readable(first) &&
        consume(first, false) && consume(second, false) && !readable(first) && !readable(second));
  check("NECP idle monitors wake on reconnect", publish_route(true) && readable(first) && readable(second));
  check("NECP all clients get the new route", consume(first, true) && readable(first) &&
        consume(first, true) && consume(second, true) && !readable(first) && !readable(second));
  check("NECP same route stays quiet", publish_route(true) && !readable(first) && !readable(second));
  check("NECP a new source on the same route wakes clients",
        publish_route(true, 0x0a000002) && readable(first) && readable(second));
  check("NECP all clients get the route's new source", consume(first, true) && readable(first) &&
        consume(first, true) && consume(second, true) && !readable(first) && !readable(second));
  int alias = dup(first);
  if (alias >= 0) trap::necp_duplicated(first, alias);


  route_addr = 0;
  mock_time += 5 * commpage::kFrequency;
  trap::necp_route_tick();
  check("NECP transient route loss stays up", !readable(first) && !readable(second));
  route_addr = 0x0a000002;
  mock_time += 2 * commpage::kFrequency;
  trap::necp_route_tick();
  check("NECP transient route recovery stays quiet", !readable(first) && !readable(second));

  route_addr = 0;
  mock_time += 15 * commpage::kFrequency;
  trap::necp_route_tick();
  check("NECP stale panel file", readable(first) && readable(second) && consume(second, false));
  trap::necp_before_fork();
  pid_t child = fork();
  trap::necp_after_fork();
  if (child == 0) {
    trap::necp_reset(trap::NecpReset::Fork);
    _exit(consume(alias, false) && consume(alias, false) && !readable(alias) ? 0 : 1);
  }
  int status = 0;
  check("NECP child drains inherited alias", child > 0 && waitpid(child, &status, 0) == child &&
        WIFEXITED(status) && WEXITSTATUS(status) == 0 && !readable(first) && !consume(first, false));
  check("NECP parent wakes after child read", publish_route(true) && readable(first) &&
        consume(first, true) && consume(first, true) && consume(second, true));
  trap::net_fd_closed(first);
  close(first);
  int replacement = eventfd(0, EFD_NONBLOCK);
  check("NECP closed number reused", alias >= 0 && replacement == first);
  mock_time += 15 * commpage::kFrequency;
  check("NECP disconnect reaches only live descriptors", publish_route(false) &&
        !readable(replacement) && readable(alias) && readable(second) && consume(alias, false));
  trap::net_fd_closed(alias);
  trap::net_fd_closed(second);
  close(alias);
  close(second);
  close(replacement);
  check("NECP last close removes watch", fcntl(route_source, F_GETFD) == -1 && errno == EBADF);
  unlink((std::string(dir) + "/network-v4").c_str());
  rmdir(test_root.c_str());
  rmdir(dir);
  test_root = "/";
}

// Connect to a port held but not listening. Each attempt leaves one real
// ECONNREFUSED for Darwin SO_ERROR, even if the caller asks for only a byte.
static void pending_error() {
  int server = socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  socklen_t size = sizeof addr;
  if (server < 0 || bind(server, reinterpret_cast<sockaddr*>(&addr), size) ||
      getsockname(server, reinterpret_cast<sockaddr*>(&addr), &size)) {
    check("SO_ERROR setup", false);
    if (server >= 0) close(server);
    return;
  }
  auto once = [&](uint64_t dst, uint32_t len, int error = 0) {
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    if (fd < 0) return false;
    pollfd p{fd, POLLOUT, 0};
    bool ready = connect(fd, reinterpret_cast<sockaddr*>(&addr), size) == -1 && errno == EINPROGRESS &&
                 poll(&p, 1, 2000) == 1 && (p.revents & POLLERR);
    auto get = [&](uint64_t value, uint64_t length) {
      return call(B_getsockopt, {static_cast<uint64_t>(fd), 0xffff, 0x1007, value, length}).err;
    };
    // A failed length read precedes consumption. A failed value write follows it.
    bool ok = ready && get(G(kData), 0) == darwin::EFAULT_;
    *P<uint32_t>(kLen) = len;
    *P<int>(kData) = -1;
    ok = ok && get(dst, G(kLen)) == error;
    int expected = -1, refused = darwin::ECONNREFUSED_;
    uint32_t used = dst ? std::min<uint32_t>(len, sizeof refused) : 0;
    if (!error) memcpy(&expected, &refused, used);
    ok = ok && *P<uint32_t>(kLen) == (error ? len : used) && *P<int>(kData) == expected;
    *P<uint32_t>(kLen) = sizeof(int);
    ok = ok && !get(G(kData), G(kLen)) && !*P<int>(kData);
    close(fd);
    return ok;
  };
  check("SO_ERROR zero length consumes", once(G(kData), 0));
  check("SO_ERROR short translated prefix", once(G(kData), 1) && once(G(kData), 2) && once(G(kData), 3));
  check("SO_ERROR full and oversized", once(G(kData), 4) && once(G(kData), 8));
  check("SO_ERROR null value consumes", once(0, 4));
  check("SO_ERROR copyout fault consumes", once(1, 8, darwin::EFAULT_));
  close(server);
}

int main() {
  setvbuf(stdout, nullptr, _IONBF, 0);
  if (!guest_map()) return 1;
  check("numeric IPv6 DNS scope", trap::dns_scope_id("7") == 7 && trap::dns_scope_id("012") == 12);
  unsigned lo = if_nametoindex("lo");
  check("named IPv6 DNS scope", lo && trap::dns_scope_id("lo") == lo);
  check("invalid IPv6 DNS scope", !trap::dns_scope_id("") && !trap::dns_scope_id("0") &&
        !trap::dns_scope_id("2147483648") && !trap::dns_scope_id("4294967297"));
  necp_monitor();
  pending_error();

  trap::Sys r = call(B_socket, {2, SOCK_STREAM, 0});
  int listener = static_cast<int>(r.v0);
  check("socket(AF_INET, SOCK_STREAM)", r.err == 0 && listener >= 0);
  darwin_in(kAddr, 0, htonl(INADDR_LOOPBACK));
  r = call(B_bind, {static_cast<uint64_t>(listener), G(kAddr), 16});
  check("bind(127.0.0.1:0)", r.err == 0);
  *P<uint32_t>(kLen) = 16;
  r = call(B_getsockname, {static_cast<uint64_t>(listener), G(kAddr), G(kLen)});
  uint16_t port = 0;
  memcpy(&port, gmem + kAddr + 2, sizeof port);
  check("getsockname", r.err == 0 && port != 0);
  r = call(B_listen, {static_cast<uint64_t>(listener), 8});
  check("listen", r.err == 0);

  int client = static_cast<int>(call(B_socket, {2, SOCK_STREAM, 0}).v0);
  darwin_in(kAddr, port, htonl(INADDR_LOOPBACK));
  r = call(B_connect, {static_cast<uint64_t>(client), G(kAddr), 16});
  check("connect to the listener", r.err == 0);
  *P<uint32_t>(kLen) = 16;
  r = call(B_accept, {static_cast<uint64_t>(listener), G(kPeer), G(kLen)});
  int server = static_cast<int>(r.v0);
  check("accept", r.err == 0 && server >= 0);

  const char urgent = 'A', normal = 'B';
  check("send an urgent byte", send(client, &urgent, 1, MSG_OOB) == 1);
  check("send a normal byte", send(client, &normal, 1, 0) == 1);
  memset(gmem + kData, 0, 16);
  r = call(B_recvfrom, {static_cast<uint64_t>(server), G(kData), 4, 0x1 , 0, 0});
  check("recv(MSG_OOB) returns the urgent byte",
        r.err == 0 && r.v0 == 1 && *P<char>(kData) == urgent);

  close(server);
  close(client);
  close(listener);

  {
    int u = static_cast<int>(call(B_socket, {2, SOCK_DGRAM, 0}).v0);
    darwin_in(kAddr, 0, htonl(INADDR_LOOPBACK));
    r = call(B_bind, {static_cast<uint64_t>(u), G(kAddr), 16});
    *P<uint32_t>(kLen) = 16;
    call(B_getsockname, {static_cast<uint64_t>(u), G(kAddr), G(kLen)});
    check("UDP socket for batch/sockopt", u >= 0 && r.err == 0);


    int ttl = 42, got = 0;
    *P<int>(kData) = ttl;
    r = call(B_setsockopt, {static_cast<uint64_t>(u), IPPROTO_IP, 4 , G(kData), sizeof(int)});
    *P<uint32_t>(kLen) = sizeof(int);
    auto r2 = call(B_getsockopt, {static_cast<uint64_t>(u), IPPROTO_IP, 4 , G(kData + 16), G(kLen)});
    got = *P<int>(kData + 16);
    check("IP_TTL round trip", r.err == 0 && r2.err == 0 && got == ttl);

    *P<int>(kData) = 4;
    r = call(B_setsockopt, {static_cast<uint64_t>(u), IPPROTO_IP, 25 , G(kData), sizeof(int)});
    *P<uint32_t>(kLen) = sizeof(int);
    r2 = call(B_getsockopt, {static_cast<uint64_t>(u), IPPROTO_IP, 25 , G(kData + 16), G(kLen)});
    check("advisory IP_BOUND_IF", r.err == 0 && r2.err == 0 && *P<int>(kData + 16) == 0);

    r = call(B_setsockopt, {static_cast<uint64_t>(u), IPPROTO_IP, 0x7f, G(kData), sizeof(int)});
    *P<uint32_t>(kLen) = sizeof(int);
    r2 = call(B_getsockopt, {static_cast<uint64_t>(u), IPPROTO_IP, 0x7f, G(kData + 16), G(kLen)});
    check("unknown sockopt refused", r.err == darwin::ENOPROTOOPT_ && r2.err == darwin::ENOPROTOOPT_);


    struct MsghdrX {
      uint64_t name;
      uint32_t name_len, pad0;
      uint64_t iov;
      int32_t count, pad1;
      uint64_t control;
      uint32_t control_len, flags;
      uint64_t datalen;
    };
    static_assert(sizeof(MsghdrX) == 56);
    memcpy(gmem + 4096, "hello", 5);
    memcpy(gmem + 4112, "world!", 6);
    auto* siov = P<iovec>(4200);
    siov[0] = {gmem + 4096, 5};
    siov[1] = {gmem + 4112, 6};
    auto* smsg = P<MsghdrX>(4400);
    memset(smsg, 0, 2 * sizeof(MsghdrX));
    for (int i = 0; i < 2; ++i) {
      smsg[i].name = G(kAddr);
      smsg[i].name_len = 16;
      smsg[i].iov = G(4200 + i * sizeof(iovec));
      smsg[i].count = 1;
    }
    r = call(B_sendmsg_x, {static_cast<uint64_t>(u), G(4400), 2, 0});
    check("sendmsg_x batch of 2", r.err == 0 && r.v0 == 2 && smsg[0].datalen == 5 && smsg[1].datalen == 6);

    memset(gmem + 4608, 0, 64);
    auto* riov = P<iovec>(4736);
    for (int i = 0; i < 3; ++i) riov[i] = {gmem + 4608 + i * 16, 16};
    auto* rmsg = P<MsghdrX>(4864);
    memset(rmsg, 0, 3 * sizeof(MsghdrX));
    for (int i = 0; i < 3; ++i) {
      rmsg[i].iov = G(4736 + i * sizeof(iovec));
      rmsg[i].count = 1;
    }
    r = call(B_recvmsg_x, {static_cast<uint64_t>(u), G(4864), 3, 0});
    check("recvmsg_x partial batch of 2/3",
          r.err == 0 && r.v0 == 2 && rmsg[0].datalen == 5 && rmsg[1].datalen == 6 &&
          memcmp(gmem + 4608, "hello", 5) == 0 && memcmp(gmem + 4624, "world!", 6) == 0);
    close(u);
  }


  {
    r = call(B_socket, {32 , SOCK_DGRAM, 2 });
    int ctl = static_cast<int>(r.v0);
    check("socket(PF_SYSTEM, SYSPROTO_CONTROL)", r.err == 0 && ctl >= 0);
    uint8_t sctl[32] = {};
    sctl[0] = 32;
    sctl[1] = 32;
    uint16_t sysaddr = 2;
    uint32_t sc_id = 2;
    memcpy(sctl + 2, &sysaddr, 2);
    memcpy(sctl + 4, &sc_id, 4);
    memcpy(gmem + kAddr, sctl, sizeof sctl);
    r = call(B_connect, {static_cast<uint64_t>(ctl), G(kAddr), sizeof sctl});
    check("connect(ntstat)", r.err == 0);

    uint8_t add_req[40] = {};
    uint64_t ctx = 1;
    uint32_t mtype = 1002;
    uint16_t mlen = 40;
    uint32_t prov = 2;
    memcpy(add_req + 0, &ctx, 8);
    memcpy(add_req + 8, &mtype, 4);
    memcpy(add_req + 12, &mlen, 2);
    memcpy(add_req + 32, &prov, 4);
    memcpy(gmem + kData, add_req, sizeof add_req);
    r = call(B_sendto, {static_cast<uint64_t>(ctl), G(kData), sizeof add_req, 0, 0, 0});
    check("ntstat ADD_ALL_SRCS", r.err == 0 && r.v0 == sizeof add_req);

    uint8_t pkt[1024] = {};
    ssize_t n1 = recv(ctl, pkt, sizeof pkt, MSG_DONTWAIT);
    uint32_t t1 = 0;
    uint64_t srcref = 0;
    if (n1 >= 32) {
      memcpy(&t1, pkt + 8, 4);
      memcpy(&srcref, pkt + 16, 8);
    }
    check("ntstat emits SRC_ADDED for pid 42", n1 == 32 && t1 == 10001 && srcref == ((2ull << 32) | 42u));
    ssize_t n2 = recv(ctl, pkt, sizeof pkt, MSG_DONTWAIT);
    uint32_t t2 = 0;
    if (n2 >= 16) memcpy(&t2, pkt + 8, 4);
    check("ntstat emits SUCCESS after ADD_ALL_SRCS", n2 == 16 && t2 == 0);

    uint8_t rem_req[24] = {};
    ctx = 2;
    mtype = 1003;
    mlen = 24;
    memcpy(rem_req + 0, &ctx, 8);
    memcpy(rem_req + 8, &mtype, 4);
    memcpy(rem_req + 12, &mlen, 2);
    memcpy(rem_req + 16, &srcref, 8);
    memcpy(gmem + kData, rem_req, sizeof rem_req);
    r = call(B_sendto, {static_cast<uint64_t>(ctl), G(kData), sizeof rem_req, 0, 0, 0});
    check("ntstat REM_SRC", r.err == 0);
    recv(ctl, pkt, sizeof pkt, MSG_DONTWAIT);
    recv(ctl, pkt, sizeof pkt, MSG_DONTWAIT);

    uint8_t upd_req[24] = {};
    ctx = 3;
    mtype = 1007;
    mlen = 24;
    uint64_t all_ref = ~0ull;
    memcpy(upd_req + 0, &ctx, 8);
    memcpy(upd_req + 8, &mtype, 4);
    memcpy(upd_req + 12, &mlen, 2);
    memcpy(upd_req + 16, &all_ref, 8);
    memcpy(gmem + kData, upd_req, sizeof upd_req);
    r = call(B_sendto, {static_cast<uint64_t>(ctl), G(kData), sizeof upd_req, 0, 0, 0});
    check("ntstat GET_UPDATE after REM_SRC", r.err == 0);
    ssize_t n3 = recv(ctl, pkt, sizeof pkt, MSG_DONTWAIT);
    uint32_t t3 = 0;
    if (n3 >= 16) memcpy(&t3, pkt + 8, 4);
    check("REM_SRC suppresses re-announcement on GET_UPDATE", n3 == 16 && t3 == 0);

    trap::necp_reset(trap::NecpReset::Exec);
    errno = 0;
    ssize_t s4 = send(ctl, "x", 1, MSG_DONTWAIT | MSG_NOSIGNAL);
    check("Exec closes ntstat peer", s4 < 0 && errno == ECONNREFUSED);
    close(ctl);
  }


  {
    const char* tmp_base = getenv("TMPDIR");
    if (!tmp_base || !*tmp_base) tmp_base = access("/data/local/tmp", W_OK) == 0 ? "/data/local/tmp" : "/tmp";
    std::string home_dir = std::string(tmp_base) + "/idroid-dns4-test-" + std::to_string(getpid());
    std::string root_dir = home_dir + "/root";
    mkdir(home_dir.c_str(), 0700);
    mkdir(root_dir.c_str(), 0700);
    std::string saved_root = test_root;
    test_root = root_dir;

    std::string dns_file = home_dir + "/network-dns";
    if (FILE* f = fopen(dns_file.c_str(), "w")) {
      fputs("2409:8050:2000:4000::1\n127.0.0.1\n198.18.0.2\n198.18.0.2\n36.158.169.100\n", f);
      fclose(f);
    }
    *P<uint64_t>(kLen) = 16;
    memset(gmem + kData, 0, 16);
    uint64_t args[6] = {0, 0, G(kData), G(kLen), 0, 0};
    trap::Sys dr = trap::dns4(args);
    in_addr want1{}, want2{};
    inet_pton(AF_INET, "198.18.0.2", &want1);
    inet_pton(AF_INET, "36.158.169.100", &want2);
    check("dns4 filters IPv6/loopback and deduplicates IPv4",
          dr.err == 0 && *P<uint64_t>(kLen) == 8 &&
          *P<uint32_t>(kData) == want1.s_addr && *P<uint32_t>(kData + 4) == want2.s_addr);


    *P<uint64_t>(kLen) = 0;
    uint64_t size_args[6] = {0, 0, 0, G(kLen), 0, 0};
    dr = trap::dns4(size_args);
    check("dns4 oldp==NULL reports required byte size", dr.err == 0 && *P<uint64_t>(kLen) == 8);

    *P<uint64_t>(kLen) = 4;
    memset(gmem + kData, 0, 16);
    dr = trap::dns4(args);
    check("dns4 short buffer returns ENOMEM with partial prefix and full length",
          dr.err == darwin::ENOMEM_ && *P<uint64_t>(kLen) == 8 &&
          *P<uint32_t>(kData) == want1.s_addr && *P<uint32_t>(kData + 4) == 0);

    if (FILE* f = fopen(dns_file.c_str(), "w")) fclose(f);
    *P<uint64_t>(kLen) = 16;
    dr = trap::dns4(args);
    check("dns4 returns 0 bytes when network-dns is empty (Private DNS)",
          dr.err == 0 && *P<uint64_t>(kLen) == 0);

    test_root = saved_root;
    unlink(dns_file.c_str());
    rmdir(root_dir.c_str());
    rmdir(home_dir.c_str());



    constexpr char kLit[] = "127.0.0.1.";
    memcpy(gmem + kPeer, kLit, sizeof(kLit) - 1);
    *P<size_t>(kLen) = 16;
    memset(gmem + kData, 0, 16);
    uint64_t rargs[6] = {0, 0, G(kData), G(kLen), G(kPeer), sizeof(kLit) - 1};
    trap::Sys rr = trap::resolve4(rargs);
    check("resolve4 short-circuits numeric 127.0.0.1.",
          rr.err == 0 && *P<size_t>(kLen) == 4 && *P<uint32_t>(kData) == htonl(INADDR_LOOPBACK));

    int dpair[2] = {-1, -1};
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, dpair) == 0) {
      uint8_t wire[512] = {};
      size_t wlen = 0;
      auto append_bytes = [&](const void* p, size_t n) {
        memcpy(wire + wlen, p, n);
        wlen += n;
      };
      auto append_be32 = [&](uint32_t v) {
        uint32_t be = htonl(v);
        append_bytes(&be, 4);
      };
      append_bytes("222", 4);

      sockaddr_in6 sa6{};
      sa6.sin6_family = AF_INET6;
      inet_pton(AF_INET6, "2001:db8::53", &sa6.sin6_addr);
      const char cname1[] = "music.163.com.lxdns.com";
      append_be32(1);
      append_be32(0); append_be32(AF_INET6); append_be32(SOCK_STREAM); append_be32(IPPROTO_TCP);
      append_be32(sizeof sa6);
      append_bytes(&sa6, sizeof sa6);
      append_be32(sizeof cname1);
      append_bytes(cname1, sizeof cname1);

      sockaddr_in sa4_1{};
      sa4_1.sin_family = AF_INET;
      inet_pton(AF_INET, "59.111.160.195", &sa4_1.sin_addr);
      const char cname2[] = "m1.music.126.net";
      append_be32(1);
      append_be32(0); append_be32(AF_INET); append_be32(SOCK_STREAM); append_be32(IPPROTO_TCP);
      append_be32(sizeof sa4_1);
      append_bytes(&sa4_1, sizeof sa4_1);
      append_be32(sizeof cname2);
      append_bytes(cname2, sizeof cname2);

      sockaddr_in sa4_2{};
      sa4_2.sin_family = AF_INET;
      inet_pton(AF_INET, "59.111.160.197", &sa4_2.sin_addr);
      append_be32(1);
      append_be32(0); append_be32(AF_INET); append_be32(SOCK_STREAM); append_be32(IPPROTO_TCP);
      append_be32(sizeof sa4_2);
      append_bytes(&sa4_2, sizeof sa4_2);
      append_be32(0);

      append_be32(0);

      pid_t srv = fork();
      if (srv == 0) {
        close(dpair[0]);
        char qbuf[256];
        (void)recv(dpair[1], qbuf, sizeof qbuf, 0);

        for (size_t pos = 0; pos < wlen; pos += 5) {
          size_t chunk = std::min<size_t>(5, wlen - pos);
          if (send(dpair[1], wire + pos, chunk, MSG_NOSIGNAL) <= 0) break;
        }
        close(dpair[1]);
        _exit(0);
      }
      close(dpair[1]);
      uint8_t out_ips[16] = {};
      size_t out_bytes = 0;
      bool qok = trap::query_dnsproxyd_stream(dpair[0], "interface.music.163.com", 23,
                                              out_ips, sizeof out_ips, &out_bytes);
      close(dpair[0]);
      int st = 0;
      if (srv > 0) waitpid(srv, &st, 0);
      check("dnsproxyd parser drains CNAME + AF_INET6 + fragmented stream",
            qok && out_bytes == 8 &&
            memcmp(out_ips, &sa4_1.sin_addr, 4) == 0 &&
            memcmp(out_ips + 4, &sa4_2.sin_addr, 4) == 0);
    }


    memset(gmem + kAddr, 0, 28);
    gmem[kAddr] = 28;
    gmem[kAddr + 1] = 30;
    *P<uint16_t>(kAddr + 2) = htons(443);
    inet_pton(AF_INET6, "2001:db8::1", gmem + kAddr + 8);
    check("connect global IPv6 on bad fd preserves EBADF",
          call(B_connect, {99999, G(kAddr), 28}).err == darwin::EBADF_);
    int null_fd = open("/dev/null", O_RDONLY | O_CLOEXEC);
    if (null_fd >= 0) {
      check("connect global IPv6 on regular file preserves ENOTSOCK",
            call(B_connect, {static_cast<uint64_t>(null_fd), G(kAddr), 28}).err == darwin::err(ENOTSOCK));
      close(null_fd);
    }
    trap::Sys v4s = call(B_socket, {2, SOCK_DGRAM, 0});
    if (!v4s.err) {
      check("connect global IPv6 on AF_INET socket preserves EAFNOSUPPORT",
            call(B_connect, {v4s.v0, G(kAddr), 28}).err == darwin::EAFNOSUPPORT_);
      close(static_cast<int>(v4s.v0));
    }
  }

  if (failures) {
    fprintf(stderr, "socktest: %d failed\n", failures);
    return 1;
  }
  printf("socktest: all ok\n");
  return 0;
}
