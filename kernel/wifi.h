// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>

#include "trap.h"
#include "wifi_band.h"

namespace idroid::wifi {

inline constexpr uint32_t kReportMagic = 0x46574449;
inline constexpr uint32_t kScanMagic = 0x53574449;
inline constexpr uint32_t kCommandMagic = 0x43574449;

inline constexpr size_t kMaxScanResults = 64;
inline constexpr size_t kMaxScanIeBytes = 512;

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
  uint8_t reserved0;
  uint32_t carplay_peer;
  uint32_t carplay_session;
};
static_assert(sizeof(Report) == 84 && offsetof(Report, carplay_peer) == 76);

struct CarPlayLink {
  uint32_t local = 0, mask = 0, peer = 0, session = 0, epoch = 0;
  bool mdns_responder = false;
  explicit operator bool() const { return session != 0; }
  bool operator==(const CarPlayLink&) const = default;
};

CarPlayLink carplay_link();
void set_bind_socket_path(const char* wifi_path);
enum class BindResult { kNotSent, kUnconfirmed, kConfirmed };
BindResult bind_carplay_socket(int fd, const CarPlayLink& link);
bool watch_carplay_socket(int fd, const CarPlayLink& link, int pinned = -1);

struct ScanEntry {
  int32_t rssi;
  uint32_t frequency;
  uint16_t capability;
  uint8_t security;
  uint8_t ssid_len;
  uint8_t ssid[32];
  uint8_t bssid[6];
  uint16_t ie_len;
  uint8_t ies[kMaxScanIeBytes];
};
static_assert(sizeof(ScanEntry) == 564);

enum CommandOp : uint32_t {
  kCmdNone = 0,
  kCmdScan = 1,
  kCmdLeaveCarPlay = 2,
  kCmdApproveCarPlay = 3,
};

struct Command {
  uint32_t magic;
  uint32_t seq;
  uint32_t op;
  uint32_t arg;
};
static_assert(sizeof(Command) == 16);

void init();

void enable();
bool enabled();

void set_client_connected(bool connected);

bool wait_for_report();
bool wait_for_report_until(std::chrono::steady_clock::time_point deadline);

void report(const Report& r);

void report_scans(uint32_t scan_seq, const ScanEntry* entries, size_t count);

std::atomic<uint32_t>* cmd_generation();
uint32_t latest_command_seq();
void wake_cmd_watchers();
bool next_command(uint32_t after_seq, Command* out, uint32_t* new_cursor);

void current(Report* out);
bool powered();
bool associated();
bool control_plane();

void before_fork();
void after_fork(bool child);

int open_kev_socket();
bool set_kev_filter(int fd, uint64_t arg, trap::Sys* out);
void on_fd_closed(int fd);
bool is_internal_fd(int fd);

bool handle_ioctl(int fd, uint32_t cmd, uint64_t arg, trap::Sys* out);

}
