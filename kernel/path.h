// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstddef>
#include <cstring>

struct stat;

namespace idroid::path {

inline constexpr size_t kMax = 4096;

inline bool has_nofollow_prefix(const char* guest) {
  return guest && strncmp(guest, "/.nofollow/", 11) == 0;
}

void set_root(const char* host_root);
const char* root();
size_t root_len();
void set_shm_parent(const char* host_dir);
const char* shm_dir();
const char* cwd();

const char* process_cwd();


int chdir(const char* guest, bool thread = false);
void thread_cwd_clear();
void fork_child();

int resolve(const char* guest, bool follow_last, char* host_out, char* guest_out = nullptr,
            const char* base_guest = nullptr, bool no_link_anywhere = false);
int resolve_stat(const char* guest, bool follow_last, char* host_out, struct stat* st_out,
                 bool* have_st, const char* base_guest = nullptr);

int link_fallback(const char* src, const char* dst, int error);
int unlink_file(const char* name);

}
