// SPDX-License-Identifier: GPL-3.0-or-later

#include "bsd_fd.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/vfs.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

#include "darwin.h"

namespace idroid::bsd_fd {
namespace d = idroid::darwin;

bool listed_at(const uint8_t* block, size_t used, size_t* at, Listed* out) {
  if (*at > used || used - *at < 21) return false;
  uint16_t reclen, namlen;
  memcpy(&reclen, block + *at + 16, 2);
  memcpy(&namlen, block + *at + 18, 2);
  if (reclen < 22 || reclen > used - *at || reclen < 22 + namlen) return false;
  memcpy(&out->ino, block + *at, 8);
  out->namlen = namlen;
  out->type = block[*at + 20];
  out->name = reinterpret_cast<const char*>(block + *at + 21);
  *at += reclen;
  return true;
}

bool listed_is_dot(const Listed& e) {
  return (e.namlen == 1 && e.name[0] == '.') || (e.namlen == 2 && e.name[0] == '.' && e.name[1] == '.');
}

int64_t getdirentries64(int fd, uint8_t* out, size_t cap, int64_t* base, int* err) {
  off_t start = lseek(fd, 0, SEEK_CUR);
  if (start < 0) {
    *err = d::err(errno);
    return -1;
  }
  char buf[8192];
  size_t used = 0;
  while (true) {
    off_t pos = lseek(fd, 0, SEEK_CUR);
    long n = syscall(SYS_getdents64, fd, buf, sizeof buf < cap ? sizeof buf : cap);
    if (n < 0) {
      *err = d::err(errno);
      return -1;
    }
    if (n == 0) break;
    long i = 0;
    bool full = false;
    while (i < n) {
      if (n - i < 20) {
        *err = d::EIO_;
        return -1;
      }
      auto* e = reinterpret_cast<struct dirent64*>(buf + i);
      if (e->d_reclen < 20 || e->d_reclen > n - i) {
        *err = d::EIO_;
        return -1;
      }
      const size_t name_cap = static_cast<size_t>(e->d_reclen - 19);
      size_t namlen = strnlen(e->d_name, name_cap);
      if (namlen >= name_cap) {
        *err = d::EIO_;
        return -1;
      }
      size_t rec = (8 + 8 + 2 + 2 + 1 + namlen + 1 + 7) & ~size_t{7};
      if (rec > cap - used) {
        lseek(fd, pos, SEEK_SET);
        full = true;
        break;
      }
      uint8_t* r = out + used;
      uint64_t ino = e->d_ino, seek = static_cast<uint64_t>(e->d_off);
      uint16_t reclen = static_cast<uint16_t>(rec), nl = static_cast<uint16_t>(namlen);
      memcpy(r, &ino, 8);
      memcpy(r + 8, &seek, 8);
      memcpy(r + 16, &reclen, 2);
      memcpy(r + 18, &nl, 2);
      r[20] = e->d_type;
      memcpy(r + 21, e->d_name, namlen + 1);
      if (rec > 21 + namlen + 1) memset(r + 21 + namlen + 1, 0, rec - (21 + namlen + 1));
      used += rec;
      pos = e->d_off;
      i += e->d_reclen;
    }
    if (full && used == 0) {
      *err = d::EINVAL_;
      return -1;
    }
    if (full || used) {
      if (!full) lseek(fd, pos, SEEK_SET);
      break;
    }
  }
  if (base) *base = start;
  return static_cast<int64_t>(used);
}

int reserve(int fd, int64_t length, int64_t* got) {
  *got = 0;
  if (length <= 0) return length ? d::EINVAL_ : 0;
  struct stat st;
  struct statfs fs;
  if (fstat(fd, &st) != 0 || fstatfs(fd, &fs) != 0) return d::err(errno);
  const int64_t block = fs.f_bsize > 0 ? static_cast<int64_t>(fs.f_bsize) : 4096;
  if (st.st_size > INT64_MAX - block) return d::ENOSPC_;
  const int64_t from = (st.st_size + block - 1) / block * block;
  if (length > INT64_MAX - block - from) return d::ENOSPC_;
  const int64_t room = (length + block - 1) / block * block;
  if (static_cast<uint64_t>(room / block) > fs.f_bavail) return d::ENOSPC_;
  while (fallocate(fd, FALLOC_FL_KEEP_SIZE, st.st_size, from + room - st.st_size) != 0)
    if (errno != EINTR) return d::err(errno);
  *got = room;
  return 0;
}

}
