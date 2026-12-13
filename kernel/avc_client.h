// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "avc_protocol.h"
#include <cerrno>
#include <cstdlib>
#include <mutex>
#include <span>
#include <sys/mman.h>
#include <sys/time.h>
#include <vector>

namespace idroid::avc {
struct Channel {
  int sock = -1;
  uint8_t* region = nullptr;
  uint32_t serial = 0;
  void reset() {
    if (region) munmap(region, kSize);
    region = nullptr;
    if (sock >= 0) close(sock);
    sock = -1;
  }
  bool timeout(int ms) {
    timeval tv{ms / 1000, (ms % 1000) * 1000};
    return !setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) &&
           !setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
  }
  bool connect_app() {
    sockaddr_un addr{};
    auto len = address(addr, getenv("IDROID_AVC"));
    if (!len) return false;
    sock = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (sock < 0 || !timeout(1500) ||
        connect(sock, reinterpret_cast<sockaddr*>(&addr), len) || !same_uid(sock)) return false;
    char version = 0;
    iovec io{&version, 1};
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))]{};
    msghdr msg{};
    msg.msg_iov = &io;
    msg.msg_iovlen = 1;
    msg.msg_control = control;
    msg.msg_controllen = sizeof(control);
    if (recvmsg(sock, &msg, MSG_CMSG_CLOEXEC) != 1) return false;
    auto* c = CMSG_FIRSTHDR(&msg);
    if (!c || c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS ||
        c->cmsg_len != CMSG_LEN(sizeof(int))) return false;
    int fd;
    memcpy(&fd, CMSG_DATA(c), sizeof(fd));
    void* p = mmap(nullptr, kSize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) return false;
    region = static_cast<uint8_t*>(p);
    return version == 1;
  }
};

struct Encoder {
  std::mutex lock;
  Channel channel;
};

inline Encoder& encoder() {
  static Encoder shared;
  return shared;
}

template <class Consume>
inline bool with_encoded(int w, int h, const uint8_t* y, int ys, const uint8_t* uv, int uvs,
                         int64_t pts, bool idr, Consume consume) {
  if (!valid(w, h) || ys < w || uvs < w || !y || !uv) return false;
  auto& shared = encoder();
  std::lock_guard guard(shared.lock);
  auto& c = shared.channel;
  bool fresh = c.sock < 0;
  if (fresh && !c.connect_app()) {
    c.reset();
    return false;
  }
  auto copy = [w](uint8_t* dst, const uint8_t* src, int stride, int rows) {
    if (stride == w) memcpy(dst, src, w * rows);
    else for (int i = 0; i < rows; ++i) memcpy(dst + w*i, src + size_t(stride)*i, w);
  };
  copy(c.region, y, ys, h);
  copy(c.region + w*h, uv, uvs, h/2);
  Frame f{pts, static_cast<uint32_t>(w), static_cast<uint32_t>(h), fresh || idr, ++c.serial};
  Reply r{};
  if (send(c.sock, &f, sizeof(f), MSG_NOSIGNAL) != sizeof(f) ||
      recv(c.sock, &r, sizeof(r), MSG_TRUNC) != sizeof(r) ||
      r.sequence != f.sequence || !r.bytes || r.bytes > kOutput || (fresh && !c.timeout(240))) {
    c.reset();
    return false;
  }
  consume(std::span<const uint8_t>(c.region + kInput, r.bytes));
  return true;
}

inline bool encode(int w, int h, const uint8_t* y, int ys, const uint8_t* uv, int uvs,
                   int64_t pts, bool idr, std::vector<uint8_t>& out) {
  return with_encoded(w, h, y, ys, uv, uvs, pts, idr, [&](std::span<const uint8_t> view) {
    out.assign(view.begin(), view.end());
  });
}
}
