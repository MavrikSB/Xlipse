// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstddef>
#include <cstdint>

#include <atomic>

#include "trap.h"

namespace idroid::proc {

void init_first(int32_t pid);
int32_t self_pid();

void* shared_slot(const char* name, size_t size);

std::atomic<uint32_t>* events_word();
bool event_state(int32_t pid, uint32_t* execs, uint32_t* forks, bool* exited, int32_t* status);

[[noreturn]] void exec_image(const char* path, const char* const* argv, const char* const* envp);

void on_exit(int status);

trap::Sys posix_spawn(trap::Ctx& c, const uint64_t* a);
trap::Sys execve(trap::Ctx& c, const uint64_t* a);
trap::Sys fork();
trap::Sys wait4(trap::Ctx& c, const uint64_t* a);
trap::Sys kill(trap::Ctx& c, const uint64_t* a);
trap::Sys getppid();
bool path_of(int32_t pid, char* out, size_t cap);
int32_t ppid_of(int32_t pid);
inline constexpr int32_t kProcessGroup = 1;
trap::Sys setsid();
trap::Sys getsid(int32_t pid);
trap::Sys setpgid(int32_t pid, int32_t pgid);
trap::Sys getpgid(int32_t pid);
int32_t pgid_of(int32_t pid);
int32_t host_pgid_of_guest(int32_t guest_pgid);
int32_t guest_pgid_of_host(int32_t host_pgid);
int task_of_pid(int32_t pid);
int32_t host_pid_of(int32_t pid);
int32_t guest_pid_of(int32_t host_pid);
int32_t guest_pid_of_signal_safe(int32_t host_pid);
void reap_auto_reaped_children();
bool take_child_exited();
bool poll_children();
int host_pids(int32_t* out, int cap);

struct Cred {
  uint32_t ruid, euid, svuid, rgid, egid, svgid;
};
Cred& cred();
inline constexpr uint32_t kAuthIdNone = UINT32_MAX - 100;
int assume_identity(uint32_t uid, uint32_t gid);
bool assumed_identity();
extern const char* g_guest_env[16];
extern int g_nguest_env;
extern const char* g_panel_env;
inline constexpr uint32_t kNoPersona = 0xffffffffu;
inline constexpr uint32_t kSystemPersona = 99;
uint32_t persona_of_pid(int32_t pid);
int32_t asid();
void set_asid(int32_t id);
int32_t asid_of_pid(int32_t pid);
void set_sandboxed();
bool sandboxed(int32_t pid);
void set_container(int32_t pid, const char* path);
bool container_of_pid(int32_t pid, char* out, size_t cap);
bool cred_of_pid(int32_t pid, Cred* out);
struct Info {
  char comm[17];
  int32_t ppid;
  Cred cred;
  bool exited;
};
bool info_of_pid(int32_t pid, Info* out);
trap::Sys suspend_resume(int32_t pid, bool suspend);
int task_suspend_resume(int task, bool suspend);

int darwin_signal_to_linux(int sig);
int linux_signal_to_darwin(int sig);

}
