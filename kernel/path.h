// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstddef>

namespace idroid::path {

inline constexpr size_t kMax = 4096;

void set_root(const char* host_root);
const char* root();
size_t root_len();
void set_shm_parent(const char* host_dir);
const char* shm_dir();
const char* cwd();
int chdir(const char* guest);

int resolve(const char* guest, bool follow_last, char* host_out, char* guest_out = nullptr,
            const char* base_guest = nullptr);

int link_fallback(const char* src, const char* dst, int error);
int unlink_file(const char* name);

}
