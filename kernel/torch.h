// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <atomic>
#include <cstdint>

namespace idroid::torch {

inline constexpr char kDevice[] = "/dev/idroid-torch";
inline constexpr uint32_t kRequestMagic = 0x52544449;
inline constexpr uint32_t kStatusMagic = 0x53544449;

inline constexpr uint32_t kRequestOff = 0;
inline constexpr uint32_t kRequestOn = 1;
inline constexpr uint32_t kRequestRelease = 2;

inline constexpr uint32_t kFlagAvailable = 1u << 0;
inline constexpr uint32_t kFlagOn = 1u << 1;
inline constexpr uint32_t kFlagHasFlash = 1u << 2;
inline constexpr uint32_t kFlagKnown = 1u << 3;
inline constexpr uint32_t kFlagBridgeEnabled = 1u << 4;
inline constexpr uint32_t kFlagOwnershipKnown = 1u << 5;
inline constexpr uint32_t kFlagRequestOwned = 1u << 6;
inline constexpr uint32_t kFlagsMask =
    kFlagAvailable | kFlagOn | kFlagHasFlash | kFlagKnown | kFlagBridgeEnabled;
inline constexpr uint32_t kMaxStrengthBound = 1024;

struct __attribute__((packed)) Request {
  uint32_t magic;
  uint32_t on;
  float level;
};
static_assert(sizeof(Request) == 12);

struct __attribute__((packed)) Status {
  uint32_t magic;
  uint32_t flags;
  uint32_t max_strength;
  float level;
};
static_assert(sizeof(Status) == 16);

void init();

bool valid_status(const Status& s);
bool valid_request(const Request& r);

void set_bridge_enabled();

void report_status(const Status& s);

void report_disconnect();

Status current_status(uint32_t* generation = nullptr);

void request(bool on, float level);

void on_process_exit();

void release_process(int32_t host_pid);

bool desired(uint32_t* op, float* level, uint32_t* generation, int32_t* owner_pid = nullptr);

std::atomic<uint32_t>* cmd_generation();

void wake_cmd_watchers();

int open_device(int accmode, bool cloexec, bool nonblock);

bool is_inherited_writable(int fd);

bool is_writable_fd(int fd);

bool is_internal_fd(int fd);

void before_fork();
void after_fork(bool child);

}
