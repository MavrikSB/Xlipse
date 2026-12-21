// SPDX-License-Identifier: GPL-3.0-or-later











#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "abi.h"


#pragma clang diagnostic ignored "-Wdeprecated-declarations"

enum { sys_proc_info = 336, sys_necp_open = 501, sys_necp_client_action = 502 };
enum {
  add = 1, remove_ = 2, copy_parameters = 3, copy_result = 4, copy_updated = 16, claim = 19,
};
enum { p_delegated_upid = 210, p_flags = 250 };

static int action(int fd, int what, const uint8_t* id, size_t id_len, void* buf, size_t len) {
  errno = 0;
  return syscall(sys_necp_client_action, fd, what, id, id_len, buf, len);
}
static int readable(int fd) {
  struct pollfd p = {fd, POLLIN, 0};
  return poll(&p, 1, 0) == 1 && (p.revents & POLLIN);
}


static uint64_t unique_id(pid_t pid) {
  uint8_t info[56] = {0};
  uint64_t unique = 0;
  syscall(sys_proc_info, 2, pid, 17, 0ull, info, (int)sizeof info);
  memcpy(&unique, info + 16, sizeof unique);
  return unique;
}

static size_t tlv(uint8_t* out, uint8_t type, const void* value, uint32_t length) {
  out[0] = type;
  memcpy(out + 1, &length, 4);
  memcpy(out + 5, value, length);
  return 5 + length;
}

static size_t parameters(uint8_t* out, uint64_t claimer, uint32_t length) {
  size_t n = tlv(out, p_flags, &(uint32_t){0}, 4);
  if (length) n += tlv(out + n, p_delegated_upid, &claimer, length);
  return n;
}
static int make(int fd, uint64_t claimer, uint32_t length, uint8_t* id) {
  uint8_t p[32];
  memset(id, 0, 16);
  return action(fd, add, id, 16, p, parameters(p, claimer, length));
}



static void try(const char* key, int fd, int what, const uint8_t* id, size_t id_len, void* buf,
                size_t len) {
  int r = action(fd, what, id, id_len, buf, len), e = r < 0 ? errno : 0;
  REC(key, "r=%s errno=%d readable=%d", r < 0 ? "-1" : r ? "a size" : "0", e, readable(fd));
}

int main(void) {
  uint8_t buf[4096], want[32], id[16];
  static const uint8_t none[16], unknown[16] = {1};
  int fd = syscall(sys_necp_open, 0), second = syscall(sys_necp_open, 0);
  REC("descriptors", "%d", fd >= 0 && second >= 0);
  uint64_t self = unique_id(getpid());


  memset(want, 0, sizeof want);
  size_t n = parameters(want, 0, 0);
  make(fd, 0, 0, id);
  memset(buf, 0, sizeof buf);
  int r = action(fd, copy_parameters, id, 16, buf, sizeof buf);
  REC("parameters", "whole=%d the client's=%d", r == (int)n, !memcmp(buf, want, n));
  REC("parameters, an exact buffer", "%d", action(fd, copy_parameters, id, 16, buf, n) == (int)n);
  try("parameters, a short buffer", fd, copy_parameters, id, 16, buf, n - 1);
  try("parameters, no buffer", fd, copy_parameters, id, 16, NULL, 0);
  try("parameters, a null id", fd, copy_parameters, none, 16, buf, sizeof buf);
  try("parameters, an unknown id", fd, copy_parameters, unknown, 16, buf, sizeof buf);
  try("parameters, the other descriptor", second, copy_parameters, id, 16, buf, sizeof buf);
  memset(buf, 0, sizeof buf);
  for (int over = 0; over < 2; ++over) {
    uint8_t large[16] = {0};

    uint32_t length = 2048 + over - 5;
    buf[0] = 251;
    memcpy(buf + 1, &length, 4);
    r = action(fd, add, large, 16, buf, 2048 + over);
    REC(over ? "add, 2049 bytes" : "add, 2048 bytes", "r=%d errno=%d", r, r ? errno : 0);
    if (!r) action(fd, remove_, large, 16, NULL, 0);
  }


  try("claim, not delegated", second, claim, id, 16, NULL, 0);
  try("claim, a null id", second, claim, none, 16, NULL, 0);
  try("claim, no id", second, claim, NULL, 16, NULL, 0);
  try("claim, an 8-byte id", second, claim, id, 8, NULL, 0);
  try("claim, an unknown id", second, claim, unknown, 16, NULL, 0);
  REC("remove", "r=%d", action(fd, remove_, id, 16, NULL, 0));
  try("remove, again", fd, remove_, id, 16, NULL, 0);
  make(fd, self, 4, id);
  try("claim, delegated in 4 bytes", second, claim, id, 16, NULL, 0);
  action(fd, remove_, id, 16, NULL, 0);


  if (geteuid() == 0 && seteuid(501)) return 1;
  r = make(second, unique_id(getppid()) + 1, 8, id);
  REC("add, delegated to another process", "r=%d errno=%d", r, r ? errno : 0);
  ABI_END();
  return 0;
}
