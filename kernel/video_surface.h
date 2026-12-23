// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

namespace idroid::trap {



struct VideoFence {
  int reader = -1, writer = -1;
  VideoFence();
  ~VideoFence();
  VideoFence(const VideoFence&) = delete;
  VideoFence& operator=(const VideoFence&) = delete;
  void drop_reader();
};

}

namespace idroid::avc {







enum class Transfer { Fallback, Complete, Failed };

inline Transfer write_surface(int socket, int ram, uint32_t start, uint32_t uv) {
  trap::VideoFence fence;
  uint8_t mode = 1;
  if (fence.writer < 0 || write(fence.writer, &mode, 1) != 1) return Transfer::Fallback;

  uint32_t offsets[] = {__builtin_bswap32(start), __builtin_bswap32(uv)};
  iovec io[] = {{&mode, 1}, {offsets, sizeof offsets}};
  int rights[] = {fence.reader, ram};
  alignas(cmsghdr) char data[CMSG_SPACE(sizeof rights)]{};
  msghdr message{};
  message.msg_iov = io;
  message.msg_iovlen = 2;
  message.msg_control = data;
  message.msg_controllen = sizeof data;
  cmsghdr* hdr = CMSG_FIRSTHDR(&message);
  hdr->cmsg_level = SOL_SOCKET;
  hdr->cmsg_type = SCM_RIGHTS;
  hdr->cmsg_len = CMSG_LEN(sizeof rights);
  memcpy(CMSG_DATA(hdr), rights, sizeof rights);
  ssize_t sent = sendmsg(socket, &message, MSG_NOSIGNAL);
  uint32_t ack;
  bool done = sent == 1 + sizeof offsets &&
              recv(socket, &ack, sizeof ack, MSG_WAITALL) == sizeof ack && ack == __builtin_bswap32(1u);
  if (!done && sent > 0) {
    uint8_t token;
    ssize_t n;
    do {
      n = read(fence.reader, &token, 1);
    } while (n < 0 && errno == EINTR);
    if (n != 1) {


      fence.drop_reader();
      pollfd writer{fence.writer, 0, 0};
      while (poll(&writer, 1, -1) < 0 && errno == EINTR) {}
    }
  }
  if (sent <= 0) return Transfer::Fallback;
  return done ? Transfer::Complete : Transfer::Failed;
}

}
