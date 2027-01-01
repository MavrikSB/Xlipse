// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

struct stat;

namespace idroid::darwin { extern bool g_macos_ssv; }

namespace idroid::path {

inline constexpr size_t kMax = 4096;

inline bool g_direct_lookup = false;

inline bool names_directory(const char* guest) {
  const size_t n = guest ? strlen(guest) : 0;
  return n > 1 && guest[n - 1] == '/';
}

inline char* append_u64(char* dst, char* end, uint64_t v) {
  char tmp[24];
  int n = 0;
  do {
    tmp[n++] = static_cast<char>('0' + (v % 10));
    v /= 10;
  } while (v);
  while (n > 0 && dst < end) *dst++ = tmp[--n];
  return dst;
}

inline char* append_int(char* dst, char* end, int v) {
  if (v < 0) {
    if (dst < end) *dst++ = '-';
    return append_u64(dst, end, static_cast<uint64_t>(-static_cast<int64_t>(v)));
  }
  return append_u64(dst, end, static_cast<uint64_t>(v));
}

inline char* append_str(char* dst, char* end, const char* s, size_t len) {
  const size_t room = dst < end ? static_cast<size_t>(end - dst) : 0;
  const size_t n = len < room ? len : room;
  if (n) memcpy(dst, s, n);
  return dst + n;
}

inline void format_proc_self_fd(char* dst, size_t cap, int fd) {
  if (!cap) return;
  char* end = dst + cap - 1;
  char* p = append_str(dst, end, "/proc/self/fd/", 14);
  p = append_int(p, end, fd);
  *p = '\0';
}

inline void format_proc_self_fdinfo(char* dst, size_t cap, int fd) {
  if (!cap) return;
  char* end = dst + cap - 1;
  char* p = append_str(dst, end, "/proc/self/fdinfo/", 18);
  p = append_int(p, end, fd);
  *p = '\0';
}

inline void format_proc_pid(char* dst, size_t cap, int pid, const char* suffix) {
  if (!cap) return;
  char* end = dst + cap - 1;
  char* p = append_str(dst, end, "/proc/", 6);
  p = append_int(p, end, pid);
  p = append_str(p, end, suffix, strlen(suffix));
  *p = '\0';
}

inline void format_proc_pid_fd(char* dst, size_t cap, int pid, int fd) {
  if (!cap) return;
  char* end = dst + cap - 1;
  char* p = append_str(dst, end, "/proc/", 6);
  p = append_int(p, end, pid);
  p = append_str(p, end, "/fd/", 4);
  p = append_int(p, end, fd);
  *p = '\0';
}

inline void format_shm_mem(char* dst, size_t cap, const char* shm, int id) {
  if (!cap) return;
  char* end = dst + cap - 1;
  char* p = append_str(dst, end, shm, strlen(shm));
  p = append_str(p, end, "/mem-", 5);
  p = append_int(p, end, id);
  *p = '\0';
}

inline bool has_nofollow_prefix(const char* guest) {
  return guest && strncmp(guest, "/.nofollow/", 11) == 0;
}

const char* firmlink_root(const char* guest);
inline constexpr char kMacData[] = "/System/Volumes/Data";
inline bool is_data_firmlink(const char* guest) {
  constexpr size_t n = sizeof kMacData - 1;
  if (!darwin::g_macos_ssv || strncmp(guest, kMacData, n) != 0) return false;
  const char* root = firmlink_root(guest + n);
  return root && !strcmp(root, guest + n);
}

void set_root(const char* host_root);
const char* root();
size_t root_len();
void init_shared_cache_gen(std::atomic<uint32_t>* shared_gen);
bool init_root_cache_gen(std::atomic<uint32_t>* fallback_gen = nullptr);
void invalidate_sys_cache();
void maybe_invalidate_sys_cache_host(const char* host_path);

inline bool strip_root(const char* host_path, char* guest_out) {
  const size_t rl = root_len();
  if (!rl || !host_path || strncmp(host_path, root(), rl) != 0) return false;
  if (rl == 1 && root()[0] == '/') {
    strcpy(guest_out, host_path);
    return true;
  }
  if (host_path[rl] != '\0' && host_path[rl] != '/') return false;
  strcpy(guest_out, host_path[rl] ? host_path + rl : "/");
  return true;
}
void set_shm_parent(const char* host_dir);
const char* shm_dir();
const char* cwd();
const char* process_cwd();
int chdir(const char* guest, bool thread = false);
int chdir_fd(int fd, bool thread = false);
int chroot(const char* guest);
int resolve_real(const char* real, bool follow_last, char* host_out, char* guest_out = nullptr);
bool to_process_name(char* real);
bool chrooted();
const char* process_root();
int fd_guest_path(int fd, char* out, char* sealed_host = nullptr);
void thread_cwd_clear();
void fork_child();

bool volfs_name(const char* guest, int32_t* fsid, uint64_t* ino, const char** rest);

extern bool (*g_path_of_id)(int32_t fsid, uint64_t ino, char* out, size_t cap);

int resolve(const char* guest, bool follow_last, char* host_out, char* guest_out = nullptr,
            const char* base_guest = nullptr, bool no_link_anywhere = false);
int resolve_stat(const char* guest, bool follow_last, char* host_out, struct stat* st_out,
                 bool* have_st, const char* base_guest = nullptr, char* guest_out = nullptr,
                 bool* missing = nullptr);

uint64_t cached_sealed_directory_inode(const char* guest);

int link_fallback(const char* src, const char* dst, int error);
int unlink_file(const char* name);
bool blob_alias(const char* name, char* body);

}
