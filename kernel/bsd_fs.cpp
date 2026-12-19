

#include <climits>
#include <vector>
#include <poll.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/time.h>
#include <sys/xattr.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>

#include "cred.h"
#include "darwin.h"
#include "cpu_topo.h"
#include "download.h"
#include "loader.h"
#include "log.h"
#include "memobj.h"
#include "path.h"
#include "trap.h"
#include "proc.h"
#include "sem.h"
#include "shm.h"
#include "threads.h"
#include "gen/trap_names.inc"

namespace idroid { extern char g_exe_path[1024]; }
namespace idroid::trap {
namespace {

using namespace idroid::gen;
namespace d = idroid::darwin;

template <typename T>
T* gp(uint64_t addr) { return reinterpret_cast<T*>(addr); }
const char* gstr(uint64_t addr) { return reinterpret_cast<const char*>(addr); }
Sys host(long r) { return r < 0 ? Sys::fail(d::err(errno)) : Sys::ok(static_cast<uint64_t>(r)); }

struct Mount {
  const char* on;
  const char* type;
  const char* from;
  uint32_t flags;
  int32_t fsid;
};
const Mount kMounts[] = {
    {"/", "apfs", "com.apple.os.update-0000000000000000@/dev/disk0s1s1", 0x1 | 0x1000 | 0x4000 | 0x8000 | 0x800000 | 0x40000000, 0x1000001},
    {"/dev", "devfs", "devfs", 0x1000 | 0x100000, 0x2000002},
    {"/private/var", "apfs", "/dev/disk0s1s2", 0x8 | 0x10 | 0x1000 | 0x8000 | 0x800000, 0x1000002},
    {"/private/preboot", "apfs", "/dev/disk0s1s3", 0x8 | 0x10 | 0x1000 | 0x8000 | 0x800000, 0x1000003},
    {"/System/Cryptexes/OS", "apfs", "/dev/disk2s1", 0x1 | 0x8 | 0x10 | 0x1000 | 0x8000 | 0x100000, 0x1000004},
};









const Mount kMacMounts[] = {
    {"/", "apfs", "/dev/disk0s1s1", 0x1000 | 0x4000 | 0x8000 | 0x800000, 0x1000001},
    {"/dev", "devfs", "devfs", 0x1000 | 0x100000, 0x2000002},
    {"/System/Volumes/Data", "apfs", "/dev/disk0s1s2", 0x8 | 0x10 | 0x1000 | 0x8000 | 0x100000 | 0x800000, 0x1000002},
    {"/System/Volumes/Preboot", "apfs", "/dev/disk0s1s3", 0x8 | 0x10 | 0x1000 | 0x8000 | 0x100000 | 0x800000, 0x1000003},
    {"/System/Cryptexes/OS", "apfs", "/dev/disk0s1s3", 0x1 | 0x8 | 0x10 | 0x1000 | 0x8000 | 0x100000, 0x1000004},
};

const Mount* active_mounts(int* count) {
  if (d::g_macos_ssv) {
    *count = sizeof kMacMounts / sizeof kMacMounts[0];
    return kMacMounts;
  }
  *count = sizeof kMounts / sizeof kMounts[0];
  return kMounts;
}

const Mount& mount_of(const char* guest) {
  int n_mounts = 0;
  const Mount* ms = active_mounts(&n_mounts);
  const Mount* best = &ms[0];
  size_t best_len = 1;
  for (int i = 0; i < n_mounts; ++i) {
    const auto& m = ms[i];
    size_t n = strlen(m.on);
    if (n > best_len && strncmp(guest, m.on, n) == 0 && (guest[n] == 0 || guest[n] == '/')) {
      best = &m;
      best_len = n;
    }
  }
  return *best;
}

void fill_statfs(const Mount& m, const char* host_path, uint8_t* out) {
  memset(out, 0, 2168);
  struct statfs hs{};
  statfs(host_path, &hs);
  uint32_t bsize = 4096;
  int32_t iosize = 1 << 20;
  uint64_t blocks = hs.f_blocks * hs.f_bsize / bsize, bfree = hs.f_bfree * hs.f_bsize / bsize,
           bavail = hs.f_bavail * hs.f_bsize / bsize, files = hs.f_files, ffree = hs.f_ffree;
  if (!d::g_macos_ssv && strcmp(m.on, "/") == 0) {
    bfree = blocks;
  }
  memcpy(out + 0, &bsize, 4);
  memcpy(out + 4, &iosize, 4);
  memcpy(out + 8, &blocks, 8);
  memcpy(out + 16, &bfree, 8);
  memcpy(out + 24, &bavail, 8);
  memcpy(out + 32, &files, 8);
  memcpy(out + 40, &ffree, 8);
  int32_t fsid[2] = {m.fsid, strcmp(m.type, "apfs") == 0 ? 0x1a : 0x13};
  memcpy(out + 48, fsid, 8);
  uint32_t type = static_cast<uint32_t>(fsid[1]), flags = m.flags;
  memcpy(out + 60, &type, 4);
  memcpy(out + 64, &flags, 4);
  strncpy(reinterpret_cast<char*>(out + 72), m.type, 15);
  strncpy(reinterpret_cast<char*>(out + 88), m.on, 1023);
  strncpy(reinterpret_cast<char*>(out + 1112), m.from, 1023);
}

int fd_guest_path(int fd, char* out) {
  char proc[64], host_path[path::kMax];
  snprintf(proc, sizeof proc, "/proc/self/fd/%d", fd);
  ssize_t n = readlink(proc, host_path, sizeof host_path - 1);
  if (n <= 0) return d::EBADF_;
  host_path[n] = 0;
  if (!path::strip_root(host_path, out)) strcpy(out, host_path);
  return 0;
}

int at_path(int64_t dirfd, const char* g, bool follow, char* host_out, char* guest_out = nullptr,
            bool no_link_anywhere = false) {
  if (g[0] == '/' || static_cast<int32_t>(dirfd) == d::AT_FDCWD_)
    return path::resolve(g, follow, host_out, guest_out, nullptr, no_link_anywhere);
  char base[path::kMax];
  if (int e = fd_guest_path(static_cast<int>(dirfd), base)) return e;
  return path::resolve(g, follow, host_out, guest_out, base, no_link_anywhere);
}

int at(int64_t dirfd, uint64_t p, bool follow, char* host_out, char* guest_out = nullptr,
       bool no_link_anywhere = false) {
  const char* g = gstr(p);
  if (!g) return d::EFAULT_;
  return at_path(dirfd, g, follow, host_out, guest_out, no_link_anywhere);
}

constexpr size_t kDarwinPathMax = 1024;
int copy_in_path(uint64_t p, char* out) {
  size_t len = 0;
  while (len < kDarwinPathMax) {
    size_t n = std::min<size_t>(kDarwinPathMax - len, 4096 - ((p + len) & 4095));
    if (!copy_in(out + len, p + len, n)) return d::EFAULT_;
    if (memchr(out + len, 0, n)) return 0;
    len += n;
  }
  return d::ENAMETOOLONG_;
}

struct AttrOut {
  uint8_t* buf;
  uint32_t cap;
  uint32_t fixed;
  uint32_t var;
  bool overflow;
  void put(const void* p, uint32_t n) {
    if (fixed + n <= cap) memcpy(buf + fixed, p, n);
    else overflow = true;
    fixed += (n + 3) & ~3u;
  }
  void put32(uint32_t v) { put(&v, 4); }
  void put64(uint64_t v) { put(&v, 8); }
  void ref(const void* p, uint32_t n) {
    int32_t off = static_cast<int32_t>(var - fixed);
    uint32_t len = n;
    uint32_t pair[2] = {static_cast<uint32_t>(off), len};
    put(pair, 8);
    if (var + n <= cap) memcpy(buf + var, p, n);
    else overflow = true;
    var += (n + 3) & ~3u;
  }
};

uint32_t cmn_size(int bit) {
  static const uint8_t k[32] = {8 , 4, 8, 4, 4, 8, 8, 8, 4, 16, 16, 16, 16, 16, 32, 4,
                                4, 4, 4, 4, 4, 4, 8 , 16, 16, 8, 8, 8 , 16, 4, 4, 20};
  return k[bit];
}



struct CloneScratch {
  char target[path::kMax];
  char data[1 << 16];
  char names[4096], value[8192];
};

int clone_entry(char* src, char* dst, bool own, CloneScratch& scratch, int depth) {
  struct stat st;
  if (lstat(src, &st) != 0) return d::err(errno);
  struct stat guest = st;
  d::apply_guest_mode(guest, src, -1, false);
  if (S_ISLNK(st.st_mode)) {
    auto& target = scratch.target;
    ssize_t n = readlink(src, target, sizeof target - 1);
    if (n < 0) return d::err(errno);
    target[n] = 0;
    if (symlink(target, dst) != 0) return d::err(errno);
  } else if (S_ISDIR(st.st_mode)) {
    if (depth > 64) return d::ELOOP_;
    if (mkdir(dst, (st.st_mode & 07777) | 0700) != 0) return d::err(errno);
    DIR* dir = opendir(src);
    if (!dir) return d::err(errno);
    const size_t slen = strlen(src), dlen = strlen(dst);
    int e = 0;
    while (dirent* de = readdir(dir)) {
      if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
      const size_t n = strlen(de->d_name) + 1;
      if (slen + 1 + n > path::kMax || dlen + 1 + n > path::kMax) { e = d::ENAMETOOLONG_; break; }
      src[slen] = dst[dlen] = '/';
      memcpy(src + slen + 1, de->d_name, n);
      memcpy(dst + dlen + 1, de->d_name, n);
      e = clone_entry(src, dst, own, scratch, depth + 1);
      src[slen] = dst[dlen] = 0;
      if (e) break;
    }
    closedir(dir);
    if (e) return e;
  } else if (S_ISFIFO(st.st_mode) || S_ISSOCK(st.st_mode) || S_ISCHR(st.st_mode) ||
             S_ISBLK(st.st_mode)) {
    if (S_ISFIFO(st.st_mode) ? mkfifo(dst, (st.st_mode & 07777) | 0600)
                             : mknod(dst, (st.st_mode & (S_IFMT | 07777)) | 0600, st.st_rdev)) {
      if (errno != EPERM) return d::err(errno);
    }
  } else if (S_ISREG(st.st_mode)) {
    int in = open(src, O_RDONLY | O_CLOEXEC);
    if (in < 0) return d::err(errno);
    if (!depth && download::importing(g_exe_path, src)) {
      if (int error = download::snapshot(in, st)) {
        close(in);
        return d::err(error);
      }
    }
    int out = open(dst, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, (st.st_mode & 07777) | 0600);
    if (out < 0) { int e = d::err(errno); close(in); return e; }
    int e = 0;
    static std::atomic<bool> g_ficlone_unsupported{false};
    bool cloned = false;
    if (!g_ficlone_unsupported.load(std::memory_order_relaxed)) {
      if (ioctl(out, 0x40049409 , in) == 0) cloned = true;
      else if (errno == EOPNOTSUPP || errno == ENOTTY || errno == EINVAL || errno == ENOSYS ||
               errno == EACCES || errno == EPERM)
        g_ficlone_unsupported.store(true, std::memory_order_relaxed);
    }
    if (!cloned) {
      off_t left = st.st_size;
      while (left > 0 && !e) {
        ssize_t k = syscall(SYS_copy_file_range, in, nullptr, out, nullptr, static_cast<size_t>(left), 0);
        if (k > 0) { left -= k; continue; }
        if (k == 0) break;
        if (errno == EINTR) continue;

        auto& buf = scratch.data;
        ssize_t r;
        while ((r = read(in, buf, sizeof buf)) > 0)
          if (write(out, buf, static_cast<size_t>(r)) != r) { e = d::err(errno); break; }
        if (r < 0) e = d::err(errno);
        break;
      }
    }


    const timespec times[] = {st.st_atim, st.st_mtim};
    if (!e && futimens(out, times) != 0) e = d::err(errno);
    close(in);
    close(out);
    if (e) { unlink(dst); return e; }
  } else {
    return d::ENOTSUP_;
  }
  if (!S_ISLNK(st.st_mode)) {

    auto& names = scratch.names;
    auto& value = scratch.value;
    ssize_t n = llistxattr(src, names, sizeof names);
    for (ssize_t i = 0; i < n; i += static_cast<ssize_t>(strlen(names + i)) + 1) {
      if (strncmp(names + i, "user.", 5) != 0 || strncmp(names + i, "user.idroid.", 12) == 0) continue;
      ssize_t v = lgetxattr(src, names + i, value, sizeof value);
      if (v >= 0) lsetxattr(dst, names + i, value, static_cast<size_t>(v), 0);
    }
    uint32_t gperms = guest.st_mode & 07777;
    uint32_t hperms = (st.st_mode & 07777) | (S_ISDIR(st.st_mode) ? 0700 : 0600);
    if (gperms != hperms) d::set_guest_mode(dst, -1, gperms, false);
    if (uint32_t fl = d::get_guest_flags(src, -1, false)) d::set_guest_flags(dst, -1, fl, false);
  }
  if (own) d::set_owner(dst, -1, proc::cred().euid, proc::cred().egid, false, true);
  else d::set_owner(dst, -1, guest.st_uid, guest.st_gid, false, true);
  return 0;
}





__attribute__((noinline)) int clone_tree(char (&src)[path::kMax], char (&dst)[path::kMax], bool own) {
  CloneScratch scratch;
  return clone_entry(src, dst, own, scratch, 0);
}

uint32_t vnode_type(mode_t m) {
  if (S_ISREG(m)) return 1;
  if (S_ISDIR(m)) return 2;
  if (S_ISBLK(m)) return 3;
  if (S_ISCHR(m)) return 4;
  if (S_ISLNK(m)) return 5;
  if (S_ISSOCK(m)) return 6;
  if (S_ISFIFO(m)) return 7;
  return 0;
}




constexpr size_t kInoCacheSize = 2048;
constexpr size_t kInoCacheStripes = 64;
struct InoPath {
  uint64_t ino = 0;
  int32_t fsid = 0;
  char path[512]{};
  bool matches(int32_t f, uint64_t i) const { return ino == i && fsid == f; }
};



struct InoCacheSlot {
  InoPath object, listed;
};
struct InoCacheStripe {
  shm::Lock lock;
  uint8_t pad[60];
};
struct InoCache {
  InoCacheStripe stripes[kInoCacheStripes];
  InoCacheSlot slots[kInoCacheSize];
};
InoCache* g_ino_cache = nullptr;

size_t ino_slot(int32_t fsid, uint64_t ino) {
  return static_cast<size_t>((static_cast<uint64_t>(static_cast<uint32_t>(fsid)) ^ ino) % kInoCacheSize);
}




constexpr size_t kLocalInoCacheSize = 512;
struct LocalInoSlot {
  std::atomic<uint32_t> seq{0};
  InoPath object, listed;
};
LocalInoSlot g_local_ino_cache[kLocalInoCacheSize];

size_t local_ino_slot(int32_t fsid, uint64_t ino) {
  return static_cast<size_t>((static_cast<uint64_t>(static_cast<uint32_t>(fsid)) ^ ino) % kLocalInoCacheSize);
}

constexpr uint64_t kFsoptNoFollow = 0x1, kFsoptUtimesNull = 0x400, kFsoptNoFollowAny = 0x800,
                   kFsoptResolveBeneath = 0x1000;

Sys do_getattrlist(const char* host_path, const char* guest_path, uint64_t alist, uint64_t buf,
                   uint64_t size, uint64_t options, int fd = -1, bool dir_only = false, bool listed = false) {
  uint32_t al[6];
  memcpy(al, gp<uint8_t>(alist), 24);
  uint32_t common = al[1], vol = al[2], dir = al[3], file = al[4];
  ILOG(kTrap, "  getattrlist %s common %#x vol %#x dir %#x file %#x fork %#x opts %#llx size %llu", guest_path, common,
       vol, dir, file, al[5], (unsigned long long)options, (unsigned long long)size);
  const bool nofollow = !dir_only && (options & (kFsoptNoFollow | kFsoptNoFollowAny)) != 0;
  struct stat st;
  int r = fd >= 0 ? fstat(fd, &st) : nofollow ? lstat(host_path, &st) : stat(host_path, &st);
  if (r != 0) return Sys::fail(d::err(errno));
  if (dir_only && !S_ISDIR(st.st_mode)) return Sys::fail(d::ENOTDIR_);
  bool need_owner = (common & (0x8000u | 0x10000u)) != 0;
  bool need_mode = (common & 0x20000u) != 0;
  d::apply_guest_mode(st, host_path, fd, !nofollow, need_owner, need_mode);
  bool returned = common & 0x80000000u;
  const uint32_t kCmnKnown = 0x7FFFFFFFu, kDirKnown = 0x3F, kFileKnown = 0x37FF & ~0x800u;
  uint32_t vol_known = 0x80000000u | 0x1 | 0x2 | 0x4 | 0x8 | 0x10 | 0x20 | 0x40 | 0x80 | 0x100 |
                       0x200 | 0x400 | 0x800 | 0x1000 | 0x2000 | 0x4000 | 0x8000 | 0x10000 | 0x20000 | 0x40000 |
                       0x80000 | 0x100000 | 0x200000 | 0x400000 | 0x800000 | 0x10000000 | 0x20000000 | 0x40000000;
  if (!returned && ((common & ~kCmnKnown) || (dir & ~kDirKnown) || (file & ~kFileKnown) || (vol & ~vol_known))) {
    ILOG(kMissing, "getattrlist %s: unsupported attrs common %#x vol %#x dir %#x file %#x", guest_path,
         common & ~kCmnKnown, vol & ~vol_known, dir & ~kDirKnown, file & ~kFileKnown);
    return Sys::fail(d::EINVAL_);
  }
  bool is_dir = S_ISDIR(st.st_mode);
  uint32_t rc = common & kCmnKnown, rv = vol & vol_known, rd = is_dir ? dir & kDirKnown : 0,
           rf = is_dir ? 0 : file & kFileKnown;
  uint32_t fixed = 4 + (returned ? 20 : 0);
  for (int b = 0; b < 31; ++b)
    if (rc & (1u << b)) fixed += (cmn_size(b) + 3) & ~3u;
  static const uint8_t kVol[31] = {4, 4, 8, 8, 8, 8, 8, 4, 4, 4, 4, 4, 8, 8, 4, 8, 8, 32, 16, 4, 8, 4, 4, 8,
                                   0, 0, 0, 0, 8, 8, 40};
  for (int b = 0; b < 31; ++b)
    if (rv & (1u << b)) fixed += kVol[b];
  static const uint8_t kDir[6] = {4, 4, 4, 8, 4, 8};
  for (int b = 0; b < 6; ++b)
    if (rd & (1u << b)) fixed += kDir[b];
  static const uint8_t kFile[14] = {4, 8, 8, 4, 4, 4, 4, 4, 8, 8, 8, 0, 8, 8};
  for (int b = 0; b < 14; ++b)
    if (rf & (1u << b)) fixed += kFile[b];

  AttrOut o{gp<uint8_t>(buf), static_cast<uint32_t>(size), 4, fixed, false};
  const bool error_packed = (rc & 0x20000000u) && (!returned || (options & 0x8 ));
  if (returned) {
    uint32_t set[5] = {(error_packed ? rc : rc & ~0x20000000u) | 0x80000000u, rv, rd, rf, 0};
    o.put(set, 20);
  }
  if (error_packed) o.put32(0);
  const char* name = strrchr(guest_path, '/');
  name = name && name[1] ? name + 1 : guest_path;
  Mount mnt = mount_of(guest_path);
  bool sealed_sys = strcmp(mnt.on, "/") == 0 && d::is_macos_sealed_guest_path(guest_path);
  if (sealed_sys) mnt.flags |= 0x1u | 0x40000000u;
  bool vol_root = strcmp(guest_path, mnt.on) == 0 || (!guest_path[0] && !mnt.on[1]);
  if (vol_root)
    st.st_ino = 2;
  else
    record_inode_path(mnt.fsid, st.st_ino, guest_path, listed);
  uint64_t parent_ino = vol_root ? 1 : 2;
  if (!vol_root && (rc & (0x80u | 0x4000000u))) {
    const char* slash = strrchr(guest_path, '/');
    if (slash && slash > guest_path) {
      char pg[path::kMax], ph[path::kMax];
      size_t plen = static_cast<size_t>(slash - guest_path);
      if (plen < sizeof pg) {
        memcpy(pg, guest_path, plen);
        pg[plen] = 0;
        if (strcmp(pg, mnt.on) == 0) {
          parent_ino = 2;
        } else if (path::resolve(pg, true, ph) == 0) {
          struct stat pst{};
          if (stat(ph, &pst) == 0) {
            parent_ino = pst.st_ino;
            record_inode_path(mnt.fsid, parent_ino, pg, listed);
          }
        }
      }
    }
  }
  auto ts = [&](const struct timespec& t) { int64_t v[2] = {t.tv_sec, t.tv_nsec}; o.put(v, 16); };
  for (int b = 0; b < 31; ++b) {
    if (!(rc & (1u << b))) continue;
    switch (1u << b) {
      case 0x1: o.ref(name, static_cast<uint32_t>(strlen(name) + 1)); break;
      case 0x2: o.put32(static_cast<uint32_t>(mnt.fsid)); break;
      case 0x4: { int32_t f[2] = {mnt.fsid, 0x1a}; o.put(f, 8); break; }
      case 0x8: o.put32(vnode_type(st.st_mode)); break;
      case 0x10: o.put32(29 ); break;
      case 0x20: case 0x40: o.put64(st.st_ino); break;
      case 0x80: o.put64(parent_ino); break;
      case 0x100: o.put32(0); break;
      case 0x200: ts(st.st_ctim); break;
      case 0x400: ts(st.st_mtim); break;
      case 0x800: ts(st.st_ctim); break;
      case 0x1000: ts(st.st_atim); break;
      case 0x2000: { struct timespec z{}; ts(z); break; }
      case 0x4000: { uint8_t z[32] = {}; o.put(z, 32); break; }
      case 0x8000: o.put32(st.st_uid); break;
      case 0x10000: o.put32(st.st_gid); break;
      case 0x20000: o.put32(st.st_mode & 0177777); break;
      case 0x40000: o.put32(d::get_guest_flags(fd >= 0 ? nullptr : host_path, fd, !nofollow)); break;
      case 0x80000: case 0x100000: o.put32(0); break;
      case 0x200000: o.put32(7); break;
      case 0x400000: o.ref("", 0); break;
      case 0x800000: case 0x1000000: { uint8_t z[16] = {}; o.put(z, 16); break; }
      case 0x2000000: o.put64(st.st_ino); break;
      case 0x4000000: o.put64(parent_ino); break;
      case 0x8000000: o.ref(guest_path, static_cast<uint32_t>(strlen(guest_path) + 1)); break;
      case 0x10000000: ts(st.st_ctim); break;
      case 0x20000000: break;
      case 0x40000000: o.put32(4); break;
    }
  }
  if (rv) {
    struct statfs hs{};
    statfs(host_path, &hs);
    uint64_t total = hs.f_blocks * hs.f_bsize, freeb = hs.f_bfree * hs.f_bsize, avail = hs.f_bavail * hs.f_bsize;
    if (!d::g_macos_ssv && strcmp(mnt.on, "/") == 0) {
      freeb = total;
    }
    static const uint8_t kVolOrder[] = {0, 1, 2, 3, 4, 23, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17,
                                        18, 19, 28, 29, 30, 20, 22, 21};
    for (int b : kVolOrder) {
      if (!(rv & (1u << b))) continue;
      switch (1u << b) {
        case 0x1: o.put32(0x1a); break;
        case 0x2: o.put32(0x4244); break;
        case 0x4: o.put64(total); break;
        case 0x8: o.put64(freeb); break;
        case 0x10: o.put64(avail); break;
        case 0x20: case 0x40: o.put64(4096); break;
        case 0x80: o.put32(1 << 20); break;
        case 0x100: case 0x200: case 0x400: case 0x800: o.put32(0); break;
        case 0x1000: o.ref(mnt.on, static_cast<uint32_t>(strlen(mnt.on) + 1)); break;
        case 0x2000: {
          const char* vn = (d::g_macos_ssv && mnt.fsid == 0x1000001) ? "Macintosh HD" : "Data";
          o.ref(vn, static_cast<uint32_t>(strlen(vn) + 1));
          break;
        }
        case 0x4000: o.put32(mnt.flags); break;
        case 0x8000: o.ref(mnt.from, static_cast<uint32_t>(strlen(mnt.from) + 1)); break;
        case 0x10000: o.put64(0); break;
        case 0x20000: {
          const uint32_t fmt_caps = 0x1 | 0x2 | 0x4 | 0x40 | 0x80 | 0x100 | 0x200 | 0x400 | 0x800 |
                                    0x2000 | (d::g_macos_ssv ? 0u : 0x4000u) | 0x10000 | 0x20000 |
                                    (sealed_sys ? 0x02000000u : 0u);
          uint32_t caps[8] = {fmt_caps,
                              0x2 | 0x8 | 0x80 | 0x100 | 0x200 | 0x400 | 0x800 | 0x4000 | 0x10000 | 0x40000 |
                                  0x80000,
                              0, 0, 0xffffffffu, 0xffffffffu, 0, 0};
          o.put(caps, 32);
          break;
        }
        case 0x40000: { uint8_t u[16] = {static_cast<uint8_t>(mnt.fsid)}; o.put(u, 16); break; }
        case 0x80000: o.put32(0); break;
        case 0x100000: o.ref("apfs", 5); break;
        case 0x200000: o.put32(0); break;
        case 0x400000: o.put32(0); break;
        case 0x800000: o.put64(total - freeb); break;
        case 0x10000000: case 0x20000000: o.put64(0); break;
        case 0x40000000: {
          uint32_t sets[10] = {kCmnKnown, vol_known, kDirKnown, kFileKnown, 0,
                               kCmnKnown, vol_known, kDirKnown, kFileKnown, 0};
          o.put(sets, 40);
          break;
        }
      }
    }
  }
  if (rd) {
    for (int b = 0; b < 6; ++b) {
      if (!(rd & (1u << b))) continue;
      switch (1u << b) {
        case 0x1: o.put32(static_cast<uint32_t>(st.st_nlink)); break;
        case 0x2: {
          uint32_t n = 0;
          if (DIR* dd = opendir(host_path)) {
            while (dirent* e = readdir(dd))
              if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) ++n;
            closedir(dd);
          }
          o.put32(n);
          break;
        }
        case 0x4: o.put32(vol_root ? 1 : 0); break;
        case 0x8: o.put64(static_cast<uint64_t>(st.st_blocks) * 512); break;
        case 0x10: o.put32(4096); break;
        case 0x20: o.put64(static_cast<uint64_t>(st.st_size)); break;
      }
    }
  }
  if (rf) {
    for (int b = 0; b < 14; ++b) {
      if (!(rf & (1u << b))) continue;
      switch (1u << b) {
        case 0x1: o.put32(static_cast<uint32_t>(st.st_nlink)); break;
        case 0x2: case 0x200: o.put64(static_cast<uint64_t>(st.st_size)); break;
        case 0x4: case 0x400: o.put64(static_cast<uint64_t>(st.st_blocks) * 512); break;
        case 0x8: case 0x10: o.put32(4096); break;
        case 0x20:
          o.put32(static_cast<uint32_t>(d::dev_from_linux(st.st_rdev)));
          break;
        case 0x40: o.put32(0); break;
        case 0x80: o.put32(1); break;
        case 0x100: o.ref("", 0); break;
        case 0x1000: case 0x2000: o.put64(0); break;
      }
    }
  }
  uint32_t total = o.var;
  if (o.overflow && !(options & 0x4 )) total = static_cast<uint32_t>(size);
  if (size >= 4) memcpy(gp<uint8_t>(buf), &total, 4);
  return Sys::ok();
}

int xattr_name(const char* darwin_name, char* out, size_t cap) {
  int n = snprintf(out, cap, "user.%s", darwin_name);
  return n > 0 && static_cast<size_t>(n) < cap ? 0 : d::ENAMETOOLONG_;
}

constexpr uint32_t kCmnSet = 0x51C7FF00u, kCmnVolSet = 0x00006700u, kVolSet = 0x80002000u, kFileSet = 0x20u;
constexpr uint64_t kAttrMaxBuffer = 8192;
constexpr uint64_t kFsoptRestrictedLookup = kFsoptResolveBeneath;

bool guest_may_write(const struct stat& st, const proc::Cred& cr) {
  if (cr.euid == 0) return true;
  if (st.st_uid == cr.euid) return (st.st_mode & 0200) != 0;
  if (st.st_gid == cr.egid) return (st.st_mode & 0020) != 0;
  return (st.st_mode & 0002) != 0;
}

Sys do_setattrlist(int held, uint64_t alist, uint64_t buf, uint64_t size, uint64_t options) {
  char host_path[32];
  snprintf(host_path, sizeof host_path, "/proc/self/fd/%d", held);
  const int fd = -1;
  const bool follow = true;
  struct stat st;
  if (fstat(held, &st) != 0) return Sys::fail(d::err(errno));

  uint32_t al[6];
  if (!copy_in(al, alist, sizeof al)) return Sys::fail(d::EFAULT_);
  if ((al[0] & 0xffffu) != 5) return Sys::fail(d::EINVAL_);
  const uint32_t common = al[1], vol = al[2], dir = al[3], file = al[4], fork = al[5];
  if (vol ? (vol & ~kVolSet) || (common & ~kCmnVolSet) || file || fork
          : (common & ~kCmnSet) || dir || (file & ~kFileSet) || fork)
    return Sys::fail(d::EINVAL_);
  if (!common && !(vol & ~0x80000000u ) && !dir && !file && !fork) return Sys::ok();
  if (size > kAttrMaxBuffer) return Sys::fail(d::ENOMEM_);
  uint8_t data[kAttrMaxBuffer];
  if (size && !copy_in(data, buf, size)) return Sys::fail(d::EFAULT_);

  uint64_t off = 0;
  bool has_times = false, has_uid = false, has_gid = false, has_mode = false, has_flags = false;
  bool mode_given = false, owner_given = false;
  struct timespec ts[2] = {{0, UTIME_OMIT}, {0, UTIME_OMIT}};
  uint32_t new_uid = 0, new_gid = 0, new_mode = 0, new_flags = 0, dropped = 0;
  for (int b = 0; b < 31; ++b) {
    if (!(common & (1u << b))) continue;
    uint32_t sz = (cmn_size(b) + 3) & ~3u;
    if (off + sz > size) return Sys::fail(d::EINVAL_);
    const uint8_t* p = data + off;
    off += sz;
    auto read_time = [&](struct timespec& out) {
      int64_t v[2];
      memcpy(v, p, 16);
      int64_t carry = v[1] / 1000000000, nsec = v[1] % 1000000000, sec;
      if (nsec < 0) { nsec += 1000000000; --carry; }
      if (__builtin_add_overflow(v[0], carry, &sec)) { sec = v[0]; nsec = carry > 0 ? 999999999 : 0; }
      out = {static_cast<time_t>(sec), static_cast<long>(nsec)};
    };
    switch (1u << b) {
      case 0x400:
        read_time(ts[1]);
        has_times = true;
        break;
      case 0x1000:
        read_time(ts[0]);
        has_times = true;
        break;
      case 0x200: case 0x800: case 0x2000: case 0x10000000:
        has_times = true;
        dropped |= 1u << b;
        break;
      case 0x8000: memcpy(&new_uid, p, 4); has_uid = owner_given = true; break;
      case 0x10000: memcpy(&new_gid, p, 4); has_gid = owner_given = true; break;
      case 0x20000: memcpy(&new_mode, p, 4); has_mode = mode_given = true; break;
      case 0x40000: memcpy(&new_flags, p, 4); has_flags = true; break;
      case 0x400000: {
        int32_t ref_off;
        uint32_t ref_len, magic, count;
        memcpy(&ref_off, p, 4);
        memcpy(&ref_len, p + 4, 4);
        int64_t start = static_cast<int64_t>(p - data) + ref_off;
        if (ref_off < 0 || start + 44 > static_cast<int64_t>(size)) return Sys::fail(d::EINVAL_);
        memcpy(&magic, data + start, 4);
        memcpy(&count, data + start + 36, 4);
        const bool no_acl = count == 0xffffffffu;
        uint64_t whole = 44 + (no_acl ? 0 : static_cast<uint64_t>(count) * 24);
        if (magic != 0x012cc16du || (!no_acl && count > 128) || whole != ref_len ||
            static_cast<uint64_t>(start) + whole > size)
          return Sys::fail(d::EINVAL_);
        dropped |= 1u << b;
        break;
      }
      default: dropped |= 1u << b; break;
    }
  }
  if (vol & 0x2000u ) {
    if (off + 8 > size) return Sys::fail(d::EINVAL_);
    ILOG(kMissing, "setattrlist: a volume's name is not kept");
    return Sys::fail(d::ENOTSUP_);
  }
  if (file & kFileSet) return Sys::fail(d::EINVAL_);
  if (dropped) ILOG(kMissing, "setattrlist: common attributes %#x are not kept", dropped);

  const proc::Cred& cr = proc::cred();
  d::apply_guest_mode(st, host_path, fd, follow);
  const bool is_link = S_ISLNK(st.st_mode);
  const bool root = cr.euid == 0;
  const bool owner = root || is_link || st.st_uid == cr.euid;
  if (has_times && !owner && (!(options & kFsoptUtimesNull) || !guest_may_write(st, cr)))
    return Sys::fail(d::EACCES_);
  new_mode &= 07777u;
  if (has_mode && new_mode == (st.st_mode & 07777u)) has_mode = false;
  if (has_mode && !owner) return Sys::fail(d::EACCES_);
  if (is_link) has_flags = false;
  const uint32_t old_flags = is_link ? 0 : d::get_guest_flags(host_path, fd, follow);
  if (has_flags) {
    if (new_flags == old_flags) has_flags = false;
    else if (!owner || (!root && ((new_flags ^ old_flags) & 0xffff0000u))) return Sys::fail(d::EPERM_);
  }
  if (has_uid && new_uid == st.st_uid) has_uid = false;
  if (has_gid && new_gid == st.st_gid) has_gid = false;
  if (has_uid && !root) return Sys::fail(d::EPERM_);
  if (has_gid && !root && (!owner || new_gid != cr.egid)) return Sys::fail(d::EPERM_);
  if (has_mode && !root &&
      (((new_mode & S_ISUID) && (has_uid ? new_uid : st.st_uid) != cr.euid) ||
       ((new_mode & S_ISGID) && (has_gid ? new_gid : st.st_gid) != cr.egid)))
    return Sys::fail(d::EPERM_);
  if (owner_given && !mode_given && (st.st_mode & (S_ISUID | S_ISGID)) && !is_link) {
    new_mode = st.st_mode & 07777u & ~static_cast<uint32_t>(S_ISUID | S_ISGID);
    has_mode = true;
  }
  constexpr uint32_t kNoChange = 0x2u | 0x4u | 0x20000u | 0x40000u;
  if ((old_flags & kNoChange) && !(has_flags && ((new_flags ^ old_flags) & kNoChange)) &&
      (has_times || has_mode || has_uid || has_gid || has_flags))
    return Sys::fail(d::EPERM_);

  if ((has_uid || has_gid) && !is_link) {
    if (int e = d::set_owner(host_path, fd, has_uid ? new_uid : st.st_uid, has_gid ? new_gid : st.st_gid, follow))
      return Sys::fail(e);
  }
  if (has_mode) {
    if (int e = d::set_guest_mode(host_path, fd, new_mode, follow)) return Sys::fail(e);
  }
  if (has_flags) {
    if (int e = d::set_guest_flags(host_path, fd, new_flags, follow)) return Sys::fail(e);
  }
  if (ts[0].tv_nsec != UTIME_OMIT || ts[1].tv_nsec != UTIME_OMIT) {
    if (utimensat(AT_FDCWD, host_path, ts, 0) != 0) return Sys::fail(d::err(errno));
  }
  return Sys::ok();
}

}

void init_ino_cache() {
  if (!g_ino_cache) g_ino_cache = shm::make<InoCache>();
}

void record_inode_path(int32_t fsid, uint64_t ino, const char* guest_path, bool listed) {
  if (!g_ino_cache || !guest_path || guest_path[0] != '/' || ino <= 2) return;
  size_t len = strlen(guest_path);
  if (len >= sizeof(InoPath::path)) return;
  {
    size_t slot = ino_slot(fsid, ino);
    shm::Hold h(g_ino_cache->stripes[slot % kInoCacheStripes].lock);
    InoCacheSlot& s = g_ino_cache->slots[slot];
    auto remember = [&](InoPath& entry) {
      entry.ino = ino;
      entry.fsid = fsid;
      memcpy(entry.path, guest_path, len + 1);
    };
    if (!listed || s.object.matches(fsid, ino)) remember(s.object);
    if (listed || s.listed.matches(fsid, ino)) remember(s.listed);
  }
  LocalInoSlot& ls = g_local_ino_cache[local_ino_slot(fsid, ino)];
  uint32_t v = ls.seq.load(std::memory_order_relaxed);
  if (!(v & 1) && ls.seq.compare_exchange_strong(v, v + 1, std::memory_order_acquire)) {
    auto remember_local = [&](InoPath& entry) {
      entry.ino = ino;
      entry.fsid = fsid;
      memcpy(entry.path, guest_path, len + 1);
    };
    if (!listed || ls.object.matches(fsid, ino)) remember_local(ls.object);
    if (listed || ls.listed.matches(fsid, ino)) remember_local(ls.listed);
    ls.seq.store(v + 2, std::memory_order_release);
  }
}





void note_inode_path(int32_t fsid, uint64_t ino, const char* guest_path) {
  record_inode_path(fsid, ino, guest_path, true);
}

const char* mount_point(int32_t fsid);

namespace {
bool find_inode_at(const char* host_dir, const char* guest_dir, int32_t fsid, uint64_t ino,
                   char* out, size_t cap, int depth, int* budget,
                   const char* const* skip_roots, size_t n_skip) {
  if (depth > 8 || *budget <= 0) return false;
  if (volume_dev(host_dir) != fsid) return false;
  DIR* d = opendir(host_dir);
  if (!d) return false;
  bool found = false;
  while (dirent* de = readdir(d)) {
    if (--*budget <= 0) break;
    if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
    char h[path::kMax], g[path::kMax];
    if (snprintf(h, sizeof h, "%s/%s", host_dir, de->d_name) >= static_cast<int>(sizeof h) ||
        snprintf(g, sizeof g, "%s/%s", strcmp(guest_dir, "/") ? guest_dir : "", de->d_name) >= static_cast<int>(sizeof g))
      continue;
    struct stat st;
    if (lstat(h, &st) != 0) continue;
    if (static_cast<uint64_t>(st.st_ino) == ino && volume_dev(h) == fsid) {


      record_inode_path(fsid, st.st_ino, g);
      int n = snprintf(out, cap, "%s", g);
      found = n > 0 && static_cast<size_t>(n) < cap;
      break;
    }
    if (S_ISDIR(st.st_mode)) {
      bool skipped = false;
      for (size_t i = 0; i < n_skip; ++i) {
        if (strcmp(g, skip_roots[i]) == 0) {
          skipped = true;
          break;
        }
      }
      if (!skipped && find_inode_at(h, g, fsid, ino, out, cap, depth + 1, budget, skip_roots, n_skip)) {
        found = true;
        break;
      }
    }
  }
  closedir(d);
  return found;
}
}

bool find_inode_path(int32_t fsid, uint64_t ino, char* out, size_t cap) {






  if (!out || cap == 0 || ino <= 2) return false;
  if (!mount_point(fsid)) return false;

  auto try_root = [&](const char* r, int start_depth, int* budget,
                      const char* const* skip, size_t n_skip) -> bool {
    char h[path::kMax];
    if (path::resolve(r, true, h) != 0) return false;
    struct stat st;
    if (lstat(h, &st) == 0 && volume_dev(h) == fsid && static_cast<uint64_t>(st.st_ino) == ino) {
      record_inode_path(fsid, st.st_ino, r);
      int n = snprintf(out, cap, "%s", r);
      return n > 0 && static_cast<size_t>(n) < cap;
    }
    return find_inode_at(h, r, fsid, ino, out, cap, start_depth, budget, skip, n_skip);
  };







  static const char* const kPriorityRoots[] = {
      "/private/var/mobile/Containers/Shared/AppGroup",
      "/private/var/mobile/Containers/Data/Application",
  };
  constexpr int kPriorityDepth = 3;
  constexpr int kPriorityBudget = 2048;
  const char* completed[sizeof kPriorityRoots / sizeof kPriorityRoots[0]];
  size_t n_completed = 0;
  for (const char* r : kPriorityRoots) {
    int budget = kPriorityBudget;
    if (try_root(r, kPriorityDepth, &budget, nullptr, 0)) return true;
    if (budget > 0) completed[n_completed++] = r;
  }



  static const char* const kRoots[] = {"/private/var/mobile", "/private/var/containers",
                                       "/private/var/db", "/private/var/tmp", "/private/tmp"};
  int budget = 4096;
  for (const char* r : kRoots) {
    if (try_root(r, 0, &budget, completed, n_completed)) return true;
    if (budget <= 0) break;
  }
  return false;
}

const char* mount_point(int32_t fsid) {
  int n_mounts = 0;
  const Mount* ms = active_mounts(&n_mounts);
  for (int i = 0; i < n_mounts; ++i)
    if (ms[i].fsid == fsid) return ms[i].on;
  return nullptr;
}

bool lookup_local_inode_path(int32_t fsid, uint64_t ino, char* out, size_t cap) {
  if (!g_ino_cache || !out || cap == 0 || ino <= 2) return false;
  const LocalInoSlot& s = g_local_ino_cache[local_ino_slot(fsid, ino)];
  uint32_t v1 = s.seq.load(std::memory_order_acquire);
  if (v1 & 1) return false;
  InoPath obj, lst;
  memcpy(&obj, &s.object, sizeof obj);
  memcpy(&lst, &s.listed, sizeof lst);
  std::atomic_thread_fence(std::memory_order_acquire);
  if (s.seq.load(std::memory_order_relaxed) != v1) return false;
  const InoPath& entry = obj.matches(fsid, ino) ? obj : lst;
  if (!entry.matches(fsid, ino)) return false;
  size_t len = strnlen(entry.path, sizeof entry.path - 1);
  if (len == 0 || len + 1 > cap) return false;
  memcpy(out, entry.path, len + 1);
  return true;
}

bool lookup_inode_path(int32_t fsid, uint64_t ino, char* out, size_t cap) {
  if (!g_ino_cache || !out || cap == 0 || ino <= 2) return false;
  {
    size_t slot = ino_slot(fsid, ino);
    shm::Hold h(g_ino_cache->stripes[slot % kInoCacheStripes].lock);
    const InoCacheSlot& s = g_ino_cache->slots[slot];
    const InoPath& entry = s.object.matches(fsid, ino) ? s.object : s.listed;
    if (entry.matches(fsid, ino)) {
      size_t len = strnlen(entry.path, sizeof entry.path - 1);
      if (len > 0 && len + 1 <= cap) {
        memcpy(out, entry.path, len + 1);
        return true;
      }
      return false;
    }
  }
  return lookup_local_inode_path(fsid, ino, out, cap);
}

int32_t volume_dev(const char* host_path) {
  size_t rl = strlen(path::root());
  while (rl > 1 && path::root()[rl - 1] == '/') --rl;
  if (strncmp(host_path, path::root(), rl) == 0 && (host_path[rl] == '/' || !host_path[rl]))
    return mount_of(host_path[rl] ? host_path + rl : "/").fsid;
  if (strncmp(host_path, "/dev", 4) == 0 && (host_path[4] == '/' || !host_path[4])) return mount_of("/dev").fsid;
  return -1;
}

int32_t volume_dev(int fd) {
  char proc[64], host_path[path::kMax];
  snprintf(proc, sizeof proc, "/proc/self/fd/%d", fd);
  ssize_t n = readlink(proc, host_path, sizeof host_path - 1);
  if (n <= 0) return -1;
  host_path[n] = 0;
  return volume_dev(host_path);
}




int fchmod_extended(int fd, uint32_t uid, uint32_t gid, int32_t mode) {
  struct stat st;
  if (fstat(fd, &st) != 0) return d::err(errno);


  if (uid == 0xffffffffu && gid == 0xffffffffu && mode == -1) return 0;
  d::apply_guest_mode(st, nullptr, fd);
  const proc::Cred& cr = proc::cred();


  if (uid != 0xffffffffu && uid != st.st_uid && cr.euid != 0) return d::EPERM_;
  if (gid != 0xffffffffu && gid != st.st_gid && cr.euid != 0 &&
      (st.st_uid != cr.euid || gid != cr.egid))
    return d::EPERM_;
  int r = 0;
  if (uid != 0xffffffffu || gid != 0xffffffffu)
    r = d::set_owner(nullptr, fd, uid == 0xffffffffu ? st.st_uid : uid,
                     gid == 0xffffffffu ? st.st_gid : gid);
  if (!r && mode != -1) r = d::set_guest_mode(nullptr, fd, static_cast<uint32_t>(mode));
  return r;
}

bool fs_call(Ctx& c, int n, const uint64_t* a, Sys* out) {
  char hp[path::kMax], hp2[path::kMax], gpath[path::kMax];
  int e;
  switch (n) {
    case B_statfs64: case B_fstatfs64: {
      if (n == B_statfs64) {
        if ((e = path::resolve(gstr(a[0]), true, hp, gpath))) { *out = Sys::fail(e); return true; }
      } else {
        if ((e = fd_guest_path(static_cast<int>(a[0]), gpath))) { *out = Sys::fail(e); return true; }
        path::resolve(gpath, true, hp);
      }
      Mount m = mount_of(gpath);
      if (strcmp(m.on, "/") == 0 && d::is_macos_sealed_guest_path(gpath))
        m.flags |= 0x1u | 0x40000000u;
      fill_statfs(m, hp, gp<uint8_t>(a[1]));
      *out = Sys::ok();
      return true;
    }
    case B_getfsstat64: {
      int n_mounts = 0;
      const Mount* ms = active_mounts(&n_mounts);
      if (!a[0]) { *out = Sys::ok(static_cast<uint64_t>(n_mounts)); return true; }
      int max = static_cast<int>(a[1] / 2168), k = 0;
      for (; k < n_mounts && k < max; ++k) {
        path::resolve(ms[k].on, true, hp);
        fill_statfs(ms[k], hp, gp<uint8_t>(a[0] + k * 2168ull));
      }
      *out = Sys::ok(static_cast<uint64_t>(k));
      return true;
    }
    case B_mkdir: case B_mkdirat: {
      bool isat = n == B_mkdirat;
      if ((e = at(isat ? static_cast<int64_t>(a[0]) : d::AT_FDCWD_, a[isat ? 1 : 0], false, hp))) { *out = Sys::fail(e); return true; }
      if (d::is_macos_sealed_host_path(hp)) { *out = Sys::fail(d::EROFS_); return true; }
      uint32_t want = static_cast<uint32_t>(a[isat ? 2 : 1]) & 07777;
      if (mkdir(hp, want | 0700) != 0) { *out = Sys::fail(d::err(errno)); return true; }
      if ((want & 0700) != 0700) d::set_guest_mode(hp, -1, want);
      d::set_owner(hp, -1, proc::cred().euid, proc::cred().egid, true, true);
      *out = Sys::ok();
      return true;
    }
    case B_clonefileat: case B_fclonefileat: {
      bool byfd = n == B_fclonefileat;
      uint32_t fl = static_cast<uint32_t>(a[byfd ? 3 : 4]);
      if (byfd) {
        char g[path::kMax];
        if ((e = fd_guest_path(static_cast<int>(a[0]), g)) || (e = path::resolve(g, true, hp))) { *out = Sys::fail(e); return true; }
      } else if ((e = at(static_cast<int64_t>(a[0]), a[1], !(fl & 1), hp))) {
        *out = Sys::fail(e);
        return true;
      }
      if ((e = at(static_cast<int64_t>(a[byfd ? 1 : 2]), a[byfd ? 2 : 3], false, hp2))) { *out = Sys::fail(e); return true; }
      if (d::is_macos_sealed_host_path(hp2)) { *out = Sys::fail(d::EROFS_); return true; }
      struct stat st;
      if (lstat(hp2, &st) == 0) { *out = Sys::fail(d::EEXIST_); return true; }
      e = clone_tree(hp, hp2, (fl & 2) || proc::cred().euid != 0);
      ILOG(kLoad, "clonefile %s -> %s flags %#x: %d", hp, hp2, fl, e);
      *out = e ? Sys::fail(e) : Sys::ok();
      return true;
    }
    case B_rmdir:
      if ((e = path::resolve(gstr(a[0]), false, hp))) { *out = Sys::fail(e); return true; }
      if (d::is_macos_sealed_host_path(hp)) { *out = Sys::fail(d::EROFS_); return true; }
      if ((e = d::app_bundle_denies(hp, proc::cred().euid, proc::cred().egid, true))) { *out = Sys::fail(e); return true; }
      ILOG(kLoad, "rmdir %s by pid %d", hp, proc::self_pid());
      *out = host(rmdir(hp));
      return true;
    case B_unlink: case B_unlinkat: {
      bool isat = n == B_unlinkat;
      if ((e = at(isat ? static_cast<int64_t>(a[0]) : d::AT_FDCWD_, a[isat ? 1 : 0], false, hp))) { *out = Sys::fail(e); return true; }
      if (d::is_macos_sealed_host_path(hp)) { *out = Sys::fail(d::EROFS_); return true; }
      if ((e = d::app_bundle_denies(hp, proc::cred().euid, proc::cred().egid, true))) { *out = Sys::fail(e); return true; }
      bool rmd = isat && (a[2] & d::AT_REMOVEDIR_);
      if (rmd) ILOG(kLoad, "rmdir %s by pid %d", hp, proc::self_pid());
      *out = host(rmd ? rmdir(hp) : path::unlink_file(hp));
      return true;
    }
    case B_rename: case B_renameat: case B_renameatx_np: {
      bool isat = n != B_rename;
      int64_t fd1 = isat ? static_cast<int64_t>(a[0]) : d::AT_FDCWD_, fd2 = isat ? static_cast<int64_t>(a[2]) : d::AT_FDCWD_;
      uint32_t fl = n == B_renameatx_np ? static_cast<uint32_t>(a[4]) : 0;


      const bool no_links = (fl & 0x10) != 0;
      if ((e = at(fd1, a[isat ? 1 : 0], false, hp, nullptr, no_links)) ||
          (e = at(fd2, a[isat ? 3 : 1], false, hp2, nullptr, no_links))) { *out = Sys::fail(e); return true; }
      if (d::is_macos_sealed_host_path(hp) || d::is_macos_sealed_host_path(hp2)) { *out = Sys::fail(d::EROFS_); return true; }
      if ((e = d::app_bundle_denies_rename(hp, hp2, proc::cred().euid, proc::cred().egid))) { *out = Sys::fail(e); return true; }

      unsigned lf = (fl & 0x2 ? 2u : 0u) | (fl & 0x4 ? 1u : 0u);
      if (fl & ~(0x6u | 0x10u)) ILOG(kMissing, "renameatx_np flags %#x", fl);
      *out = host(lf ? syscall(SYS_renameat2, AT_FDCWD, hp, AT_FDCWD, hp2, lf) : rename(hp, hp2));
      return true;
    }
    case B_symlink: case B_symlinkat: {
      uint64_t target = a[0], lp = n == B_symlink ? a[1] : a[2];
      int64_t fd = n == B_symlink ? d::AT_FDCWD_ : static_cast<int64_t>(a[1]);
      if ((e = at(fd, lp, false, hp))) { *out = Sys::fail(e); return true; }
      if (d::is_macos_sealed_host_path(hp)) { *out = Sys::fail(d::EROFS_); return true; }
      *out = host(symlink(gstr(target), hp));
      return true;
    }
    case B_link: case B_linkat: {
      bool isat = n == B_linkat;
      if ((e = at(isat ? static_cast<int64_t>(a[0]) : d::AT_FDCWD_, a[isat ? 1 : 0], true, hp)) ||
          (e = at(isat ? static_cast<int64_t>(a[2]) : d::AT_FDCWD_, a[isat ? 3 : 1], false, hp2))) { *out = Sys::fail(e); return true; }
      if (d::is_macos_sealed_host_path(hp2)) { *out = Sys::fail(d::EROFS_); return true; }
      if (d::is_macos_sealed_host_path(hp)) { *out = Sys::fail(d::EXDEV_); return true; }
      if (link(hp, hp2) == 0) *out = Sys::ok();
      else {
        int le = errno;
        e = path::link_fallback(hp, hp2, le);
        if (e && (le == EACCES || le == EPERM || le == EXDEV || le == ENOSYS || le == EOPNOTSUPP)) {
          struct stat lst;
          if (::lstat(hp, &lst) == 0 && S_ISREG(lst.st_mode) && ::lstat(hp2, &lst) != 0 && errno == ENOENT)
            e = clone_tree(hp, hp2, false);
          else
            e = d::err(le);
        } else if (e) {
          e = d::err(e);
        }
        *out = e ? Sys::fail(e) : Sys::ok();
      }
      return true;
    }
    case B_chmod_extended: {
      if ((e = at(d::AT_FDCWD_, a[0], true, hp))) { *out = Sys::fail(e); return true; }
      if (d::is_macos_sealed_host_path(hp)) { *out = Sys::fail(d::EROFS_); return true; }
      int r = 0;
      if (static_cast<int32_t>(a[3]) != -1) r = d::set_guest_mode(hp, -1, static_cast<uint32_t>(a[3]));
      *out = r ? Sys::fail(r) : Sys::ok();
      return true;
    }
    case B_chmod: case B_fchmodat: {
      bool isat = n == B_fchmodat;
      if ((e = at(isat ? static_cast<int64_t>(a[0]) : d::AT_FDCWD_, a[isat ? 1 : 0], true, hp))) { *out = Sys::fail(e); return true; }
      int r = d::set_guest_mode(hp, -1, static_cast<uint32_t>(a[isat ? 2 : 1]));
      *out = r ? Sys::fail(r) : Sys::ok();
      return true;
    }
    case B_fchmod: {
      int r = d::set_guest_mode(nullptr, static_cast<int>(a[0]), static_cast<uint32_t>(a[1]));
      *out = r ? Sys::fail(r) : Sys::ok();
      return true;
    }
    case B_fchmod_extended: {

      int r = fchmod_extended(static_cast<int>(a[0]), static_cast<uint32_t>(a[1]),
                              static_cast<uint32_t>(a[2]), static_cast<int32_t>(a[3]));
      *out = r ? Sys::fail(r) : Sys::ok();
      return true;
    }
    case B_chown: case B_lchown: case B_fchown: case B_fchownat: {
      struct stat st;
      bool follow = n != B_lchown && !(n == B_fchownat && (a[4] & 0x20 ));
      int fd = n == B_fchown ? static_cast<int>(a[0]) : -1;
      if (fd < 0) {
        e = n == B_fchownat ? at(static_cast<int64_t>(a[0]), a[1], follow, hp) : path::resolve(gstr(a[0]), follow, hp);
        if (e) { *out = Sys::fail(e); return true; }
      }
      int r = fd >= 0 ? fstat(fd, &st) : follow ? stat(hp, &st) : lstat(hp, &st);
      if (r != 0) { *out = Sys::fail(d::err(errno)); return true; }
      d::apply_guest_mode(st, fd >= 0 ? nullptr : hp, fd, follow);
      int k = n == B_fchownat ? 2 : 1;
      uint32_t uid = static_cast<uint32_t>(a[k]), gid = static_cast<uint32_t>(a[k + 1]);
      if (proc::cred().euid != 0 && ((uid != 0xffffffffu && uid != st.st_uid) || st.st_uid != proc::cred().euid)) {
        *out = Sys::fail(d::EPERM_);
        return true;
      }
      int err_own = d::set_owner(fd >= 0 ? nullptr : hp, fd, uid == 0xffffffffu ? st.st_uid : uid,
                                 gid == 0xffffffffu ? st.st_gid : gid, follow);
      *out = err_own ? Sys::fail(err_own) : Sys::ok();
      return true;
    }
    case B_chflags: {
      if ((e = path::resolve(gstr(a[0]), true, hp))) { *out = Sys::fail(e); return true; }
      int r = d::set_guest_flags(hp, -1, static_cast<uint32_t>(a[1]), true);
      *out = r ? Sys::fail(r) : Sys::ok();
      return true;
    }
    case B_fchflags: {
      int r = d::set_guest_flags(nullptr, static_cast<int>(a[0]), static_cast<uint32_t>(a[1]));
      *out = r ? Sys::fail(r) : Sys::ok();
      return true;
    }
    case B_utimes: case B_futimes: {
      struct timeval tv[2], *tp = nullptr;
      if (a[1]) {

        struct { int64_t sec; int32_t usec; int32_t pad; } dtv[2];
        memcpy(dtv, gp<uint8_t>(a[1]), sizeof dtv);
        tv[0] = {dtv[0].sec, dtv[0].usec};
        tv[1] = {dtv[1].sec, dtv[1].usec};
        tp = tv;
      }
      if (n == B_futimes) {
        if (d::is_macos_sealed_fd(static_cast<int>(a[0]))) { *out = Sys::fail(d::EROFS_); return true; }
        *out = host(futimes(static_cast<int>(a[0]), tp));
        return true;
      }
      if ((e = path::resolve(gstr(a[0]), true, hp))) { *out = Sys::fail(e); return true; }
      if (d::is_macos_sealed_host_path(hp)) { *out = Sys::fail(d::EROFS_); return true; }
      *out = host(utimes(hp, tp));
      return true;
    }
    case B_truncate:
      if ((e = path::resolve(gstr(a[0]), true, hp))) { *out = Sys::fail(e); return true; }
      if (d::is_macos_sealed_host_path(hp)) { *out = Sys::fail(d::EROFS_); return true; }
      *out = host(truncate(hp, static_cast<off_t>(a[1])));
      return true;
    case B_ftruncate:
      if (d::is_macos_sealed_fd(static_cast<int>(a[0]))) { *out = Sys::fail(d::EROFS_); return true; }
      if (is_log_file(static_cast<int>(a[0]))) {
        logf("ikernel: pid %d (%s) truncates the kernel log (fd %d): refused", proc::self_pid(), g_exe_path,
             static_cast<int>(a[0]));
        *out = Sys::ok();
        return true;
      }
      *out = host(ftruncate(static_cast<int>(a[0]), static_cast<off_t>(a[1])));
      return true;
    case B_fsync: case B_fsync_nocancel:
      *out = fcntl(static_cast<int>(a[0]), F_GETFD) < 0 ? Sys::fail(d::EBADF_) : Sys::ok();
      return true;
    case B_sync: *out = Sys::ok(); return true;
    case B_chdir:
      e = path::chdir(gstr(a[0]));
      if (!e) proc::set_cwd(path::process_cwd());
      *out = e ? Sys::fail(e) : Sys::ok();
      return true;
    case B_fchdir:
      if ((e = fd_guest_path(static_cast<int>(a[0]), gpath))) { *out = Sys::fail(e); return true; }
      e = path::chdir(gpath);
      if (!e) proc::set_cwd(path::process_cwd());
      *out = e ? Sys::fail(e) : Sys::ok();
      return true;
    case B___pthread_chdir:
      *out = (e = path::chdir(gstr(a[0]), true)) ? Sys::fail(e) : Sys::ok();
      return true;
    case B___pthread_fchdir:
      if (static_cast<int>(a[0]) == -1) { path::thread_cwd_clear(); *out = Sys::ok(); return true; }
      if ((e = fd_guest_path(static_cast<int>(a[0]), gpath))) { *out = Sys::fail(e); return true; }
      *out = (e = path::chdir(gpath, true)) ? Sys::fail(e) : Sys::ok();
      return true;
    case B_pipe: {
      int fds[2];
      if (pipe(fds) != 0) { *out = Sys::fail(d::err(errno)); return true; }
      *out = Sys::ok(static_cast<uint64_t>(fds[0]), static_cast<uint64_t>(fds[1]));
      return true;
    }
    case B_pipe2: {
      int flags = static_cast<int>(a[1]);
      if (flags & ~(d::O_NONBLOCK_ | d::O_CLOEXEC_ | d::O_CLOFORK_)) {
        *out = Sys::fail(d::EINVAL_);
        return true;
      }
      int lflags = ((flags & d::O_NONBLOCK_) ? O_NONBLOCK : 0) |
                   ((flags & d::O_CLOEXEC_) ? O_CLOEXEC : 0);
      int fds[2];
      if (pipe2(fds, lflags) != 0) { *out = Sys::fail(d::err(errno)); return true; }
      *out = Sys::ok(static_cast<uint64_t>(fds[0]), static_cast<uint64_t>(fds[1]));
      return true;
    }
    case B_poll: case B_poll_nocancel: {
      uint32_t nfds = static_cast<uint32_t>(a[1]);
      if (nfds > 4096) { *out = Sys::fail(d::EINVAL_); return true; }
      struct pollfd* gfds = gp<struct pollfd>(a[0]);
      struct pollfd stack_fds[64];
      std::vector<struct pollfd> heap_fds;
      struct pollfd* fds = stack_fds;
      if (nfds > 64) {
        heap_fds.resize(nfds);
        fds = heap_fds.data();
      }
      for (uint32_t i = 0; i < nfds; ++i) {
        fds[i] = gfds[i];
        fds[i].events = static_cast<short>((fds[i].events & 0x3f) | ((fds[i].events & 0xc0) ? POLLIN : 0));
      }
      const int timeout = static_cast<int>(a[2]);
      int r = poll(fds, nfds, timeout);
      if (r < 0) { *out = Sys::fail(d::err(errno)); return true; }
      for (uint32_t i = 0; i < nfds; ++i) {
        short ev = fds[i].revents & 0x3f;
        if ((ev & POLLERR) && (gfds[i].events & (POLLIN | 0x40)) && icmp_poll_err_is_readable(fds[i].fd)) {
          ev = static_cast<short>((ev & ~POLLERR) | POLLIN);
        }
        if ((ev & POLLIN) && (gfds[i].events & 0x40)) ev |= 0x40;
        gfds[i].revents = ev;
      }
      *out = Sys::ok(static_cast<uint64_t>(r));
      return true;
    }
    case B_select: case B_select_nocancel: case B_pselect: case B_pselect_nocancel: {
      int nd = static_cast<int>(a[0]);
      if (nd < 0 || nd > 4096) { *out = Sys::fail(d::EINVAL_); return true; }
      bool ps = n == B_pselect || n == B_pselect_nocancel;
      uint8_t* sets[3] = {a[1] ? gp<uint8_t>(a[1]) : nullptr, a[2] ? gp<uint8_t>(a[2]) : nullptr,
                          a[3] ? gp<uint8_t>(a[3]) : nullptr};
      int timeout = -1;
      if (a[4]) {
        int64_t sec;
        memcpy(&sec, gp<uint8_t>(a[4]), 8);
        int64_t sub = 0;
        if (ps) memcpy(&sub, gp<uint8_t>(a[4]) + 8, 8);
        else { int32_t us; memcpy(&us, gp<uint8_t>(a[4]) + 8, 4); sub = int64_t{us} * 1000; }
        if (sec < 0 || sub < 0 || sub >= 1000000000ll) { *out = Sys::fail(d::EINVAL_); return true; }
        if (sec > INT32_MAX / 1000) {
          timeout = INT32_MAX;
        } else {
          int64_t ms = sec * 1000 + (sub + 999999) / 1000000;
          timeout = ms > INT32_MAX ? INT32_MAX : static_cast<int>(ms);
        }
      }
      static const short kEv[3] = {POLLIN, POLLOUT, POLLPRI};
      struct pollfd stack_fds[64];
      std::vector<struct pollfd> heap_fds;
      uint32_t nfds = 0;
      auto push_fd = [&](int fd, short ev) {
        if (nfds < 64 && heap_fds.empty()) {
          stack_fds[nfds++] = {fd, ev, 0};
        } else {
          if (heap_fds.empty()) heap_fds.assign(stack_fds, stack_fds + nfds);
          heap_fds.push_back({fd, ev, 0});
          ++nfds;
        }
      };
      for (int fd = 0; fd < nd; ++fd) {
        short ev = 0;
        for (int k = 0; k < 3; ++k)
          if (sets[k] && (sets[k][fd / 8] >> (fd % 8) & 1)) ev |= kEv[k];
        if (ev) push_fd(fd, ev);
      }
      struct pollfd* fds = heap_fds.empty() ? stack_fds : heap_fds.data();
      int r = poll(fds, nfds, timeout);
      if (r < 0) { *out = Sys::fail(d::err(errno)); return true; }
      for (int k = 0; k < 3; ++k)
        if (sets[k]) memset(sets[k], 0, (static_cast<size_t>(nd) + 31) / 32 * 4);
      int ready = 0;
      for (uint32_t i = 0; i < nfds; ++i) {
        auto& f = fds[i];
        if (f.revents & POLLNVAL) { *out = Sys::fail(d::EBADF_); return true; }
        for (int k = 0; k < 3; ++k) {
          short hit = k == 2 ? POLLPRI : static_cast<short>(kEv[k] | POLLERR | POLLHUP);
          if (sets[k] && (f.events & kEv[k]) && (f.revents & hit)) {
            sets[k][f.fd / 8] |= static_cast<uint8_t>(1u << (f.fd % 8));
            ++ready;
          }
        }
      }
      *out = Sys::ok(static_cast<uint64_t>(ready));
      return true;
    }
    case B_flock: *out = host(flock(static_cast<int>(a[0]), static_cast<int>(a[1]))); return true;
    case B_getdtablesize: *out = Sys::ok(1000); return true;
    case B_umask: *out = Sys::ok(umask(static_cast<mode_t>(a[0]))); return true;
    case B_mkfifo:
      if ((e = path::resolve(gstr(a[0]), false, hp))) { *out = Sys::fail(e); return true; }
      if (d::is_macos_sealed_host_path(hp)) { *out = Sys::fail(d::EROFS_); return true; }
      *out = host(mkfifo(hp, static_cast<mode_t>(a[1])));
      return true;
    case B_pathconf: case B_fpathconf: {
      static const int64_t kVals[] = {0, 32767, 255, 255, 255, 1024, 512, 1, 0, 0, 0, 1, 1, 64};
      int64_t name = static_cast<int64_t>(a[1]);
      *out = Sys::ok(name >= 0 && name < 14 ? static_cast<uint64_t>(kVals[name]) : 0);
      return true;
    }
    case B_getattrlist: case B_getattrlistat: case B_fgetattrlist: {
      if (n == B_fgetattrlist) {
        if ((e = fd_guest_path(static_cast<int>(a[0]), gpath))) { *out = Sys::fail(e); return true; }
        path::resolve(gpath, true, hp);
        *out = do_getattrlist(hp, gpath, a[1], a[2], a[3], a[4], static_cast<int>(a[0]));
        return true;
      }
      bool isat = n == B_getattrlistat;
      uint64_t opts = isat ? a[5] : a[4];
      const char* gpth = gstr(a[isat ? 1 : 0]);
      if (!gpth) { *out = Sys::fail(d::EFAULT_); return true; }
      size_t len = strlen(gpth);
      const bool dir_only = len > 0 && gpth[len - 1] == '/';
      const bool follow = dir_only || !(opts & (kFsoptNoFollow | kFsoptNoFollowAny));
      const bool no_links = (opts & kFsoptNoFollowAny) != 0;
      if ((e = at_path(isat ? static_cast<int64_t>(a[0]) : d::AT_FDCWD_, gpth, follow, hp,
                       gpath, no_links))) { *out = Sys::fail(e); return true; }
      *out = do_getattrlist(hp, gpath, a[isat ? 2 : 1], a[isat ? 3 : 2], a[isat ? 4 : 3], opts, -1, dir_only);
      return true;
    }
    case B_setattrlist: case B_setattrlistat: case B_fsetattrlist: {
      if (n == B_fsetattrlist) {
        int fd = static_cast<int>(a[0]);
        int held = fd < 0 ? -1 : fcntl(fd, F_DUPFD_CLOEXEC, 0);
        if (held < 0) { *out = Sys::fail(d::EBADF_); return true; }
        char link[32], target[8];
        snprintf(link, sizeof link, "/proc/self/fd/%d", held);
        if (readlink(link, target, sizeof target) > 0 && target[0] != '/') *out = Sys::fail(d::EINVAL_);
        else if (d::is_macos_sealed_fd(held)) *out = Sys::fail(d::EROFS_);
        else *out = do_setattrlist(held, a[1], a[2], a[3], a[4]);
        close(held);
        return true;
      }
      bool isat = n == B_setattrlistat;
      int64_t dirfd = isat ? static_cast<int64_t>(a[0]) : d::AT_FDCWD_;
      uint64_t opts = isat ? a[5] : a[4];
      if (opts & kFsoptRestrictedLookup) {
        ILOG(kMissing, "%s: lookup options %#llx are not kept", bsd_name(n),
             static_cast<unsigned long long>(opts & kFsoptRestrictedLookup));
        *out = Sys::fail(d::ENOTSUP_);
        return true;
      }
      char name[kDarwinPathMax];
      if ((e = copy_in_path(a[isat ? 1 : 0], name))) { *out = Sys::fail(e); return true; }
      size_t len = strlen(name);
      const bool dir_only = len > 0 && name[len - 1] == '/';
      bool follow = dir_only || !(opts & (kFsoptNoFollow | kFsoptNoFollowAny));
      if (name[0] != '/' && static_cast<int32_t>(dirfd) != d::AT_FDCWD_) {
        struct stat ds;
        if (fstat(static_cast<int>(dirfd), &ds) != 0) { *out = Sys::fail(d::EBADF_); return true; }
        if (!S_ISDIR(ds.st_mode)) { *out = Sys::fail(d::ENOTDIR_); return true; }
      }
      const bool no_links = (opts & kFsoptNoFollowAny) != 0;
      if ((e = at_path(dirfd, name, follow, hp, nullptr, no_links))) { *out = Sys::fail(e); return true; }
      if (d::is_macos_sealed_host_path(hp)) { *out = Sys::fail(d::EROFS_); return true; }
      int held = open(hp, O_PATH | O_CLOEXEC | (follow ? 0 : O_NOFOLLOW) | (dir_only ? O_DIRECTORY : 0));
      if (held < 0) { *out = Sys::fail(d::err(errno)); return true; }
      *out = do_setattrlist(held, a[isat ? 2 : 1], a[isat ? 3 : 2], a[isat ? 4 : 3], opts);
      close(held);
      return true;
    }
    case B_shm_open: case B_shm_unlink: {
      const char* nm = gstr(a[0]);
      char safe[256];
      size_t k = 0;
      for (const char* q = nm; *q && k < sizeof safe - 1; ++q) safe[k++] = *q == '/' ? '_' : *q;
      safe[k] = 0;
      const char* hdir = path::shm_dir();
      mkdir(hdir, 0777);
      snprintf(hp, sizeof hp, "%s/%s", hdir, safe);
      if (n == B_shm_unlink) { *out = host(unlink(hp)); return true; }
      *out = host(open(hp, d::open_flags_to_linux(static_cast<int>(a[1])) | O_CLOEXEC, static_cast<mode_t>(a[2])));
      return true;
    }
    case B_sem_open: case B_sem_unlink: {
      const char* nm = gstr(a[0]);
      char safe[256];
      size_t k = 0;
      for (const char* q = nm; *q && k < sizeof safe - 1; ++q) safe[k++] = *q == '/' ? '_' : *q;
      safe[k] = 0;
      const char* hdir = path::shm_dir();
      mkdir(hdir, 0777);
      snprintf(hp, sizeof hp, "%s/sem-%s", hdir, safe);
      if (n == B_sem_unlink) { *out = host(unlink(hp)); return true; }
      int oflag = static_cast<int>(a[1]);
      int lf = O_RDWR | O_CLOEXEC;
      if (oflag & d::O_CREAT_) lf |= O_CREAT;
      if (oflag & d::O_EXCL_) lf |= O_EXCL;
      int fd = open(hp, O_RDWR | O_CLOEXEC);
      if (fd >= 0 && (lf & O_EXCL) && (lf & O_CREAT)) { close(fd); *out = Sys::fail(d::EEXIST_); return true; }
      if (fd < 0 && (lf & O_CREAT)) {
        char tmp[path::kMax + 32];
        snprintf(tmp, sizeof tmp, "%s.%d", hp, getpid());
        fd = open(tmp, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
        if (fd >= 0) {
          uint32_t v = static_cast<uint32_t>(a[3]);
          bool ok = pwrite(fd, &v, 4, 0) == 4 && ftruncate(fd, 4096) == 0;
          if (!ok || syscall(SYS_renameat2, AT_FDCWD, tmp, AT_FDCWD, hp, 1 ) != 0) {
            close(fd);
            unlink(tmp);
            fd = ok ? open(hp, O_RDWR | O_CLOEXEC) : -1;
          }
        }
      }
      *out = host(fd);
      return true;
    }
    case B_sem_close: *out = host(close(static_cast<int>(a[0]))); return true;
    case B_sem_wait: case B_sem_wait_nocancel: case B_sem_trywait: case B_sem_post: {
      void* m = mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, static_cast<int>(a[0]), 0);
      if (m == MAP_FAILED) { *out = Sys::fail(d::EINVAL_); return true; }
      auto* w = static_cast<std::atomic<uint32_t>*>(m);
      if (n == B_sem_post) {
        sem::post(w);
        *out = Sys::ok();
      } else if (n == B_sem_trywait) {
        int e = sem::trywait(w);
        *out = e ? Sys::fail(e) : Sys::ok();
      } else {
        sem::wait(w);
        *out = Sys::ok();
      }
      munmap(m, 4096);
      return true;
    }
    case B_getattrlistbulk: {
      int dfd = static_cast<int>(a[0]);
      char dir_guest[path::kMax];
      if ((e = fd_guest_path(dfd, dir_guest))) { *out = Sys::fail(e); return true; }
      if (a[4] & 0x40) {
        *out = Sys::ok(0);
        return true;
      }
      char dir_host[path::kMax];
      path::resolve(dir_guest, true, dir_host);
      uint64_t used = 0, count = 0;
      uint8_t dbuf[4096];
      while (true) {
        off_t pos = lseek(dfd, 0, SEEK_CUR);
        long nb = syscall(SYS_getdents64, dfd, dbuf, sizeof dbuf);
        if (nb <= 0) break;
        bool full = false;
        for (long i = 0; i < nb;) {
          auto* de = reinterpret_cast<struct dirent64*>(dbuf + i);
          i += de->d_reclen;
          if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) { pos = de->d_off; continue; }
          char ch[path::kMax], cg[path::kMax];
          snprintf(ch, sizeof ch, "%s/%s", dir_host, de->d_name);
          snprintf(cg, sizeof cg, "%s/%s", strcmp(dir_guest, "/") ? dir_guest : "", de->d_name);
          uint64_t left = a[3] - used;
          alignas(8) uint8_t rec[8192];
          Sys r = do_getattrlist(ch, cg, a[1], reinterpret_cast<uint64_t>(rec), sizeof rec - 8,
                                 1  | (a[4] & 0x8 ), -1, false,
                                 true);
          uint32_t len = 0;
          memcpy(&len, rec, 4);
          uint64_t adv = (len + 7) & ~7ull;
          if (r.err || len < 4 || len > sizeof rec - 8) { pos = de->d_off; continue; }
          if (adv > left) { full = true; break; }
          memset(rec + len, 0, adv - len);
          uint32_t l32 = static_cast<uint32_t>(adv);
          memcpy(rec, &l32, 4);
          memcpy(gp<uint8_t>(a[2] + used), rec, adv);
          used += adv;
          ++count;
          pos = de->d_off;
        }
        lseek(dfd, pos, SEEK_SET);
        if (full) break;
      }
      *out = Sys::ok(count);
      return true;
    }
    case B_getxattr: case B_fgetxattr: {
      char nm[256];
      if ((e = xattr_name(gstr(a[1]), nm, sizeof nm))) { *out = Sys::fail(e); return true; }
      ssize_t r;
      if (n == B_fgetxattr) r = fgetxattr(static_cast<int>(a[0]), nm, gp<void>(a[2]), a[3]);
      else {
        if ((e = path::resolve(gstr(a[0]), !(a[5] & 1), hp))) { *out = Sys::fail(e); return true; }
        r = (a[5] & 1) ? lgetxattr(hp, nm, gp<void>(a[2]), a[3]) : getxattr(hp, nm, gp<void>(a[2]), a[3]);
      }
      if (r < 0 && (errno == ENODATA || errno == ENOTSUP || errno == EOPNOTSUPP)) { *out = Sys::fail(d::ENOATTR_); return true; }
      *out = host(r);
      return true;
    }
    case B_setxattr: case B_fsetxattr: {
      char nm[256];
      if ((e = xattr_name(gstr(a[1]), nm, sizeof nm))) { *out = Sys::fail(e); return true; }
      int r;
      if (n == B_fsetxattr) {
        if (d::is_macos_sealed_fd(static_cast<int>(a[0]))) { *out = Sys::fail(d::EROFS_); return true; }
        r = fsetxattr(static_cast<int>(a[0]), nm, gp<void>(a[2]), a[3], 0);
      } else {
        if ((e = path::resolve(gstr(a[0]), !(a[5] & 1), hp))) { *out = Sys::fail(e); return true; }
        if (d::is_macos_sealed_host_path(hp)) { *out = Sys::fail(d::EROFS_); return true; }
        r = (a[5] & 1) ? lsetxattr(hp, nm, gp<void>(a[2]), a[3], 0)
                       : setxattr(hp, nm, gp<void>(a[2]), a[3], 0);
      }
      *out = (r < 0 && (errno == ENOTSUP || errno == EOPNOTSUPP)) ? Sys::ok() : host(r);
      return true;
    }
    case B_removexattr: case B_fremovexattr: {
      char nm[256];
      if ((e = xattr_name(gstr(a[1]), nm, sizeof nm))) { *out = Sys::fail(e); return true; }
      int r;
      if (n == B_fremovexattr) {
        if (d::is_macos_sealed_fd(static_cast<int>(a[0]))) { *out = Sys::fail(d::EROFS_); return true; }
        r = fremovexattr(static_cast<int>(a[0]), nm);
      } else {
        if ((e = path::resolve(gstr(a[0]), !(a[2] & 1), hp))) { *out = Sys::fail(e); return true; }
        if (d::is_macos_sealed_host_path(hp)) { *out = Sys::fail(d::EROFS_); return true; }
        r = (a[2] & 1) ? lremovexattr(hp, nm) : removexattr(hp, nm);
      }
      if (r < 0 && (errno == ENODATA || errno == ENOTSUP || errno == EOPNOTSUPP)) { *out = Sys::fail(d::ENOATTR_); return true; }
      *out = host(r);
      return true;
    }
    case B_listxattr: case B_flistxattr: *out = Sys::ok(0); return true;
    case B_setsid: *out = proc::setsid(); return true;
    case B_getsid: *out = proc::getsid(static_cast<int32_t>(a[0])); return true;
    case B_setpgid: *out = proc::setpgid(static_cast<int32_t>(a[0]), static_cast<int32_t>(a[1])); return true;
    case B_getpgid: *out = proc::getpgid(static_cast<int32_t>(a[0])); return true;
    case B_getpgrp: *out = proc::getpgid(0); return true;
    case B_setuid: case B_seteuid: case B_setgid: case B_setegid:
    case B_setreuid: case B_setregid: {
      proc::Cred& cr = proc::cred();
      bool gid = n == B_setgid || n == B_setegid || n == B_setregid;
      cred::Ids ids{gid ? cr.rgid : cr.ruid, gid ? cr.egid : cr.euid,
                    gid ? cr.svgid : cr.svuid};
      cred::Which which = cred::kSet;
      if (n == B_seteuid || n == B_setegid) which = cred::kSetEffective;
      else if (n == B_setreuid || n == B_setregid) which = cred::kSetBoth;
      if (!cred::set_ids(ids, which, static_cast<uint32_t>(a[0]),
                         static_cast<uint32_t>(a[1]), cr.euid == 0)) {
        *out = Sys::fail(d::EPERM_);
        return true;
      }
      (gid ? cr.rgid : cr.ruid) = ids.real;
      (gid ? cr.egid : cr.euid) = ids.eff;
      (gid ? cr.svgid : cr.svuid) = ids.saved;
      ILOG(kTrap, "  cred uid %u/%u/%u gid %u/%u/%u", cr.ruid, cr.euid, cr.svuid, cr.rgid, cr.egid, cr.svgid);
      *out = Sys::ok();
      return true;
    }
    case B_settid: case B_settid_with_pid: {
      uint32_t uid = static_cast<uint32_t>(a[0]), gid = static_cast<uint32_t>(a[1]);
      if (n == B_settid_with_pid) {
        proc::Cred other;
        if (!a[1]) uid = gid = proc::kAuthIdNone;
        else if (!proc::cred_of_pid(static_cast<int32_t>(a[0]), &other)) { *out = Sys::fail(d::ESRCH_); return true; }
        else uid = other.euid, gid = other.egid;
      }
      int e = proc::assume_identity(uid, gid);
      ILOG(kTrap, "  thread cred uid %u gid %u: %d", proc::cred().euid, proc::cred().egid, e);
      *out = e ? Sys::fail(e) : Sys::ok();
      return true;
    }
    case B_setgroups: case B_initgroups: case B_setlogin:
      *out = Sys::ok();
      return true;
    case B_getgroups:
      if (a[0] && a[1]) { uint32_t g0 = proc::cred().egid; memcpy(gp<uint8_t>(a[1]), &g0, 4); }
      *out = Sys::ok(1);
      return true;
    case B_getlogin:
      if (a[0] && a[1] >= 5) memcpy(gp<char>(a[0]), "root", 5);
      *out = Sys::ok();
      return true;
    case B_getpriority: *out = Sys::ok(0); return true;
    case B_setpriority: {
      int which = static_cast<int>(a[0]);
      int who = static_cast<int>(a[1]);
      int prio = static_cast<int>(static_cast<int32_t>(a[2]));
      if (who == 0) {
        if (which == 3) {
          if (prio == 0x1000) cpu_topo::apply_qos_cached(2);
          else if (prio == 0) cpu_topo::apply_qos_cached(4);
        } else if (which == 4) {
          if (prio == 0x1000) cpu_topo::set_process_background(true);
          else if (prio == 0) cpu_topo::set_process_background(false);
        }
      }
      *out = Sys::ok();
      return true;
    }
    case B_mount: case B_unmount: case B_fmount: case B_funmount:
      if (n == B_mount || n == B_unmount)
        ILOG(kMissing, "%s %s: pretended", bsd_name(n), n == B_mount ? gstr(a[1]) : gstr(a[0]));
      else
        ILOG(kMissing, "%s fd %lld: pretended", bsd_name(n), (long long)a[n == B_fmount ? 1 : 0]);
      *out = Sys::ok();
      return true;
    default:
      return false;
  }
}

}
