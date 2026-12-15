// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstddef>
#include <cstdint>

#include "trap.h"

namespace idroid::wifi {

enum Security : uint8_t {
  kSecUnknown = 0,
  kSecOpen = 1,
  kSecWep = 2,
  kSecWpa2Psk = 3,
  kSecWpa3Sae = 4,
  kSecEap = 5,
};

struct Report {
  uint32_t powered;
  uint32_t associated;
  int32_t rssi;
  uint32_t frequency;
  uint32_t link_speed;
  uint32_t ipv4_addr;
  uint32_t ipv4_mask;
  uint32_t ipv4_gw;
  uint32_t ssid_len;
  uint8_t ssid[32];
  uint8_t bssid[6];
  uint8_t security;
  uint8_t reserved[9];
};
static_assert(sizeof(Report) == 84);

inline constexpr uint8_t kEn0Mac[6] = {0x02, 0xd2, 0x7a, 0x00, 0x00, 0x01};

void init();

void enable();
bool enabled();

bool wait_for_report();

void report(const Report& r);

void current(Report* out);
bool powered();
bool associated();

void before_fork();
void after_fork(bool child);

int open_kev_socket();
bool set_kev_filter(int fd, uint64_t arg, trap::Sys* out);
void on_fd_closed(int fd);
bool is_internal_fd(int fd);

bool handle_ioctl(int fd, uint32_t cmd, uint64_t arg, trap::Sys* out);

}
