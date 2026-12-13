// SPDX-License-Identifier: GPL-3.0-or-later
#include "accessory_route.h"

#include <net/if.h>

#include <cerrno>
namespace idroid::path {
const char* root() { return "./root"; }
}
int main(int argc, char** argv) {
  if (argc != 3) return 1;
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_storage peer{};
  auto& v = reinterpret_cast<sockaddr_in&>(peer);
  v.sin_family = AF_INET;
  inet_pton(AF_INET, "192.0.2.1", &v.sin_addr);
  v.sin_port = htons(7001);
  if (!idroid::trap::accessory_route(fd, peer)) return 2;
  unsigned ix = 999;
  socklen_t len = 4;
  if (getsockopt(fd, IPPROTO_IP, IP_UNICAST_IF, &ix, &len) || ix != 0) return 3;
  v.sin_port = htons(7000);
  bool selected = idroid::trap::accessory_route(fd, peer);
  if (selected != (argv[1][0] == '1')) return 4;
  if (getsockopt(fd, IPPROTO_IP, IP_UNICAST_IF, &ix, &len) ||
      ntohl(ix) != (selected ? if_nametoindex(argv[2]) : 0))
    return 5;
  puts(selected ? "PASS scoped TCP, unrelated port unchanged" : "PASS retired endpoint rejected");
  close(fd);
}
