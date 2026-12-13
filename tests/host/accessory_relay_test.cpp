// SPDX-License-Identifier: GPL-3.0-or-later
#include <cstdio>

#include "../../kernel/accessory_auth.h"
int main(int argc, char** argv) {
  uint8_t record[32];
  int f = open("accessory-route", O_RDONLY);
  if (f < 0 || read(f, record, 32) != 32 || memcmp(record, "IDR2", 4) || record[4] != 4 || record[5] != 127)
    return 2;
  close(f);
  int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
  if (argc == 2) {
    if (record[27] || record[28] || idroid::trap::relay_connect(fd, record, "ble.key")) return 3;
    puts("PASS withdrawn");
    return 0;
  }
  int invalid = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
  record[31] ^= 1;
  if (idroid::trap::relay_connect(invalid, record, "ble.key")) return 8;
  close(invalid);
  record[31] ^= 1;
  if (!idroid::trap::relay_connect(fd, record, "ble.key")) return 4;
  uint32_t n = htonl(1234);
  if (send(fd, &n, 4, MSG_NOSIGNAL) != 4) return 5;
  pollfd wait{fd, POLLIN, 0};
  if (poll(&wait, 1, 4000) <= 0 || read(fd, &n, 4) != 4 || ntohl(n) != 1235) return 6;
  if (shutdown(fd, SHUT_WR)) return 7;
  puts("PASS authenticated nonblocking TCP echo");
}
