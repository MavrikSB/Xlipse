// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstdarg>
#include <cstdint>

namespace idroid {

enum class Log : uint32_t {
  kTrap = 1u << 0,
  kMissing = 1u << 1,
  kLoad = 1u << 2,
  kVm = 1u << 3,
  kPath = 1u << 4,
  kEnter = 1u << 5,
  kCaller = 1u << 6,
  kFrames = 1u << 7,
  kBluetooth = 1u << 8,
};

extern uint32_t g_log_mask;
extern char g_log_only[256];
uint32_t g_log_full_mask();
void log_program(const char* base);
inline constexpr int kLogFd = 1000;
void log_init();
bool is_log_file(int fd, const char* path = nullptr);
inline bool log_on(Log l) { return (g_log_mask & static_cast<uint32_t>(l)) != 0; }

void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void vlogf(const char* fmt, va_list ap);
[[noreturn]] void fatal(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

}

#define ILOG(kind, ...)                                     \
  do {                                                      \
    if (::idroid::log_on(::idroid::Log::kind)) ::idroid::logf(__VA_ARGS__); \
  } while (0)
