// SPDX-License-Identifier: GPL-3.0-or-later
#include <signal.h>
#include <sys/stat.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <ctime>

#include "../kernel/accessory_auth.h"

static bool refresh_wifi(int fd, const char* key, uint8_t* nonce, uint8_t* request) {
  using namespace idroid::trap;
  uint8_t proof[32], packet[64 * 65 + 32], part[32];
  ble_mac(key, 7, nonce, request, proof);
  if (!accessory_proof(proof, request + 32)) return false;
  ble_mac(key, 8, nonce, request, proof);
  if (request[4] > 32) return false;
  const int length = 64 * (1 + 2 * request[4]);
  if (send(fd, proof, 32, MSG_NOSIGNAL) != 32 || recv(fd, packet, length + 32, MSG_WAITALL) != length + 32)
    return false;
  for (int i = 0; i < length; i += 64) {
    if (i <= 64 * request[4] && (memcmp(packet + i, "WIF1", 4) || packet[i + 5] > 32)) return false;
    ble_mac(key, 9 + i / 32, proof, packet + i, part);
    ble_mac(key, 10 + i / 32, part, packet + i + 32, proof);
  }
  if (!accessory_proof(proof, packet + length)) return false;
  int out = open("wlan-state.new", O_CREAT | O_TRUNC | O_NOFOLLOW | O_WRONLY | O_CLOEXEC, 0600);
  if (out < 0) return false;
  bool ok = write(out, packet, length) == length;
  if (close(out) || !ok || rename("wlan-state.new", "wlan-state")) {
    unlink("wlan-state.new");
    return false;
  }
  return true;
}

int main(int argc, char** argv) {
  using namespace idroid::trap;
  if (argc != 2) return 2;
  int kernel = atoi(argv[1]);
  char key[64];
  if (kernel <= 1 || !accessory_key("ble.key", key)) return 2;
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = htons(37852);
  int server = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  int on = 1;
  if (server < 0 || setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on) ||
      bind(server, reinterpret_cast<sockaddr*>(&addr), sizeof addr) || listen(server, 4))
    return 1;
  while (!kill(kernel, 0)) {
    struct stat st {};
    if (getenv("IDROID_WIFI") && !stat("wlan-state", &st) && time(nullptr) - st.st_mtime > 18)
      unlink("wlan-state");
    pollfd wait{server, POLLIN, 0};
    if (poll(&wait, 1, 1000) <= 0) continue;
    int fd = accept(server, nullptr, nullptr);
    if (fd < 0) continue;
    timeval timeout{1, 0};
    uint8_t nonce[32], body[64], proof[32];
    const bool scan =
        getenv("IDROID_WIFI") && !stat("wlan-refresh", &st) && time(nullptr) - st.st_mtime <= 15;
    if (getrandom(nonce, 32, 0) != 32) {
      close(fd);
      continue;
    }
    if (scan) memcpy(nonce, "SCN1", 4);
    if (!setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout) &&
        send(fd, nonce, 32, MSG_NOSIGNAL) == 32 && recv(fd, body, 64, MSG_WAITALL) == 64) {
      if (!memcmp(body, "WRQ3", 4) && getenv("IDROID_WIFI")) {
        if (refresh_wifi(fd, key, nonce, body) && scan) unlink("wlan-refresh");
        close(fd);
        continue;
      }
      if (memcmp(body, "IDR2", 4)) {
        close(fd);
        continue;
      }
      ble_mac(key, 3, nonce, body, proof);
      if (accessory_proof(proof, body + 32)) {
        int out = open("accessory-route.new", O_CREAT | O_TRUNC | O_NOFOLLOW | O_WRONLY | O_CLOEXEC, 0600);
        if (out >= 0) {
          bool ok = write(out, body, 32) == 32;
          if (!close(out) && ok && !rename("accessory-route.new", "accessory-route")) {
            ble_mac(key, 4, nonce, body, proof);
            send(fd, proof, 32, MSG_NOSIGNAL);
          } else
            unlink("accessory-route.new");
        }
      }
    }
    close(fd);
  }
  if (getenv("IDROID_WIFI")) unlink("wlan-state");
}
