// SPDX-License-Identifier: GPL-3.0-or-later

#include "darwin.h"

#include <fcntl.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/xattr.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <unistd.h>

#include "path.h"

namespace idroid::darwin {

int err(int e) {
  if (e >= 1 && e <= 34 && e != 11) return e;
  switch (e) {
    case EAGAIN: return EAGAIN_;
    case EDEADLK: return EDEADLK_;
    case ENAMETOOLONG: return ENAMETOOLONG_;
    case ENOLCK: return ENOLCK_;
    case ENOSYS: return ENOSYS_;
    case ENOTEMPTY: return ENOTEMPTY_;
    case ELOOP: return ELOOP_;
    case ENOMSG: return 91;
    case EIDRM: return 90;
    case ENODATA: return ENOATTR_;
    case ETIME: return 101;
    case EPROTO: return 100;
    case EBADMSG: return 94;
    case EOVERFLOW: return EOVERFLOW_;
    case EILSEQ: return 92;
    case ENOTSOCK: return ENOTSOCK_;
    case EDESTADDRREQ: return 39;
    case EMSGSIZE: return 40;
    case EPROTOTYPE: return 41;
    case ENOPROTOOPT: return ENOPROTOOPT_;
    case EPROTONOSUPPORT: return EPROTONOSUPPORT_;
    case ESOCKTNOSUPPORT: return 44;
    case EOPNOTSUPP: return ENOTSUP_;
    case EPFNOSUPPORT: return 46;
    case EAFNOSUPPORT: return EAFNOSUPPORT_;
    case EADDRINUSE: return 48;
    case EADDRNOTAVAIL: return 49;
    case ENETDOWN: return 50;
    case ENETUNREACH: return 51;
    case ENETRESET: return 52;
    case ECONNABORTED: return 53;
    case ECONNRESET: return 54;
    case ENOBUFS: return 55;
    case EISCONN: return 56;
    case ENOTCONN: return 57;
    case ESHUTDOWN: return 58;
    case ETOOMANYREFS: return 59;
    case ETIMEDOUT: return ETIMEDOUT_;
    case ECONNREFUSED: return ECONNREFUSED_;
    case EHOSTDOWN: return 64;
    case EHOSTUNREACH: return 65;
    case EALREADY: return EALREADY_;
    case EINPROGRESS: return EINPROGRESS_;
    case ESTALE: return 70;
    case EDQUOT: return 69;
    case ECANCELED: return ECANCELED_;
    case EOWNERDEAD: return EOWNERDEAD_;
    case ENOTRECOVERABLE: return 104;
    default: return EIO_;
  }
}

int open_flags_to_linux(int d, const char* host_path) {
  int l = d & O_ACCMODE_;
  if (d & O_NONBLOCK_) l |= O_NONBLOCK;
  if (d & O_APPEND_) l |= O_APPEND;
  if (d & (O_NOFOLLOW_ | O_NOFOLLOW_ANY_)) l |= O_NOFOLLOW;
  if (d & O_CREAT_) l |= O_CREAT;
  if (d & O_TRUNC_) l |= O_TRUNC;
  if (d & O_EXCL_) l |= O_EXCL;
  if (d & O_NOCTTY_) l |= O_NOCTTY;
  if (d & O_DIRECTORY_) l |= O_DIRECTORY;
  if (d & O_DSYNC_) l |= O_DSYNC;
  if (d & O_CLOEXEC_) l |= O_CLOEXEC;
  if (d & O_SYMLINK_) {
    l |= O_NOFOLLOW;
    struct stat st;
    if (!host_path || lstat(host_path, &st) != 0 || !(S_ISREG(st.st_mode) || S_ISDIR(st.st_mode))) l |= O_PATH;
  }
  return l;
}

int32_t dev_from_linux(uint64_t dev) {
  uint32_t major = static_cast<uint32_t>((dev >> 8) & 0xfff);
  uint32_t minor = static_cast<uint32_t>((dev & 0xff) | ((dev >> 12) & 0xfff00));
  return static_cast<int32_t>(((major & 0xff) << 24) | (minor & 0xffffff));
}

void rusage_from_linux(const struct ::rusage& in, void* out) {
  struct ::rusage r = in;
  r.ru_maxrss *= 1024;
  static_assert(sizeof r == 144, "Darwin's struct rusage is 144 bytes");
  memcpy(out, &r, sizeof r);
}

void stat_from_linux(const struct ::stat& s, stat64_* o) {
  *o = {};
  o->dev = static_cast<int32_t>(s.st_dev);
  o->mode = static_cast<uint16_t>(s.st_mode);
  o->nlink = static_cast<uint16_t>(s.st_nlink);
  o->ino = s.st_ino;
  o->uid = s.st_uid;
  o->gid = s.st_gid;
  o->rdev = dev_from_linux(s.st_rdev);
  o->atime = {s.st_atim.tv_sec, s.st_atim.tv_nsec};
  o->mtime = {s.st_mtim.tv_sec, s.st_mtim.tv_nsec};
  o->ctime = {s.st_ctim.tv_sec, s.st_ctim.tv_nsec};
  o->birthtime = o->ctime;
  o->size = s.st_size;
  o->blocks = s.st_blocks;
  o->blksize = static_cast<int32_t>(s.st_blksize);
}

}

namespace idroid::proc {
void pty_ids(unsigned n, uint32_t* uid_out, uint32_t* gid_out) __attribute__((weak));
uint32_t pty_owner(unsigned n) __attribute__((weak));
uint32_t pty_gid(unsigned n) __attribute__((weak));
bool pty_mode(unsigned n, uint16_t* out) __attribute__((weak));
bool set_pty_mode(unsigned n, uint32_t mode) __attribute__((weak));
}

namespace idroid::darwin {

static bool is_devpts(const struct ::stat& st) {
  return S_ISCHR(st.st_mode) && major(st.st_rdev) == 136;
}

int set_guest_mode(const char* host_path, int fd, uint32_t mode, bool follow) {
  if (host_path ? is_read_only_host_path(host_path) : is_read_only_fd(fd)) return EROFS_;
  struct ::stat st;
  int r = fd >= 0 ? fstat(fd, &st) : (follow ? stat(host_path, &st) : lstat(host_path, &st));
  if (r != 0) return err(errno);
  uint32_t perms = mode & 07777;
  if (S_ISLNK(st.st_mode)) {
    if (g_set_symlink_mode)
      g_set_symlink_mode(st.st_dev, st.st_ino, static_cast<uint16_t>(perms));
    return 0;
  }
  if (is_devpts(st)) {
    uint32_t host_perms = (perms & 0777) | 0600;
    r = fd >= 0 ? fchmod(fd, host_perms) : chmod(host_path, host_perms);
    if (r != 0 && errno != EACCES && errno != EPERM) return err(errno);
    const int saved_errno = r != 0 ? errno : 0;
    const bool stored = proc::set_pty_mode && proc::set_pty_mode(minor(st.st_rdev), perms);
    if (r != 0 && !stored) return err(saved_errno);
    return 0;
  }
  uint32_t host_perms = (perms & 0777) | (S_ISDIR(st.st_mode) ? 0700 : 0600);
  r = fd >= 0 ? fchmod(fd, host_perms) : chmod(host_path, host_perms);
  if (r != 0) return err(errno);
  uint16_t v = static_cast<uint16_t>(perms);
  if (host_perms != perms) {
    if (fd >= 0) fsetxattr(fd, kModeAttr, &v, 2, 0);
    else setxattr(host_path, kModeAttr, &v, 2, 0);
  } else {
    if (fd >= 0) fremovexattr(fd, kModeAttr);
    else removexattr(host_path, kModeAttr);
  }
  return 0;
}

constexpr const char* kOwnerAttr = "user.idroid.owner";
constexpr const char* kFlagsAttr = "user.idroid.flags";
constexpr const char* kDocumentAttr = "user.idroid.docid";

bool is_immutable_system_path(const char* host_path) {
  if (!host_path) return false;
  if (strncmp(host_path, "/dev/", 5) == 0 || strcmp(host_path, "/dev") == 0) return true;
  const char* root = path::root();
  size_t rl = path::root_len();
  if (!rl || strncmp(host_path, root, rl) != 0) return false;
  const char* rel = host_path + rl;
  if (rel[0] != '/') return false;
  auto match = [&](const char* prefix, size_t n) {
    return strncmp(rel, prefix, n) == 0 && (rel[n] == 0 || rel[n] == '/');
  };
  if (match("/usr/local", 10)) return false;
  if (g_macos_ssv) return is_macos_sealed_guest_path(rel);
  return match("/System", 7) || match("/Applications", 13) || match("/usr", 4) ||
         match("/bin", 4) || match("/sbin", 5);
}

static int new_document_id(uint32_t* document) {
  constexpr const char* last = "user.idroid.lastdocid";
  int root = open(path::root(), O_RDONLY | O_CLOEXEC | O_DIRECTORY);
  if (root < 0) return err(errno);
  int e = 0;
  for (int tries = 0; flock(root, LOCK_EX | LOCK_NB); ++tries) {
    if (errno != EWOULDBLOCK || tries == 16) { e = err(errno); break; }
    usleep(1000);
  }
  if (!e) {
    uint32_t id = 0;
    ssize_t n = fgetxattr(root, last, &id, sizeof id);
    if (n < 0 && errno != ENODATA) e = err(errno);
    else if (n >= 0 && n != sizeof id) e = EIO_;
    else if (id == UINT32_MAX) e = ENOSPC_;
    else {
      ++id;
      if (fsetxattr(root, last, &id, sizeof id, 0)) e = err(errno);
      else *document = id;
    }
  }
  close(root);
  return e;
}

struct FileFlags {
  uint32_t flags, id;
};

struct SaveFlags {
  FileFlags before, after;
  uint64_t dev, parent;
  char name[256];
};

static int save_name(const char* proc, SaveFlags& record) {
  char file[4096];
  ssize_t n = readlink(proc, file, sizeof file);
  if (n < 0) return err(errno);
  if (n == sizeof file) return ENAMETOOLONG_;
  file[n] = 0;
  char* slash = strrchr(file, '/');
  if (!slash || strlen(slash + 1) >= sizeof record.name) return EIO_;
  strcpy(record.name, slash + 1);
  slash[1] = 0;
  struct ::stat parent;
  if (stat(file, &parent)) return err(errno);
  record.dev = parent.st_dev;
  record.parent = parent.st_ino;
  return 0;
}

bool absent_guest_flags(const char* host_path) {
  return lgetxattr(host_path, kFlagsAttr, nullptr, 0) < 0 && errno == ENODATA;
}

int stage_guest_flags(const char* proc, uint32_t flags, uint32_t id, uint32_t next) {
  SaveFlags record{};
  record.before = {flags, id};
  record.after = {next ? flags | UF_TRACKED_ : flags & ~UF_TRACKED_, next};
  if (int e = save_name(proc, record)) return e;
  return setxattr(proc, kFlagsAttr, &record, sizeof record, 0) ? err(errno) : 0;
}

static int write_flags(const char* host_path, int fd, bool follow, FileFlags value) {
  size_t size = value.id ? sizeof value : sizeof value.flags;
  int r = fd >= 0 ? fsetxattr(fd, kFlagsAttr, &value, size, 0)
                  : follow ? setxattr(host_path, kFlagsAttr, &value, size, 0)
                           : lsetxattr(host_path, kFlagsAttr, &value, size, 0);
  if (r != 0 && (g_macos_ssv || value.id || (errno != ENOTSUP && errno != EOPNOTSUPP))) return err(errno);
  return 0;
}

int compare_guest_flags(const char* file, uint32_t uid, uint32_t owner, uint32_t expected,
                        uint32_t desired, uint32_t* actual) {
  if (int e = read_guest_flags(file, -1, true, actual, nullptr)) return e;
  if (uid && (uid != owner || ((desired ^ *actual) & 0xffff0000u))) return EPERM_;
  if (*actual != expected) return 0;
  if (*actual == desired && !(tracks_documents() && (desired & UF_TRACKED_))) return 0;
  return set_guest_flags(file, -1, desired);
}

int set_guest_flags(const char* host_path, int fd, uint32_t flags, bool follow) {
  if (host_path ? is_read_only_host_path(host_path) : is_read_only_fd(fd)) return EROFS_;
  struct ::stat st;
  int r = fd >= 0 ? fstat(fd, &st) : (follow ? stat(host_path, &st) : lstat(host_path, &st));
  if (r != 0) return err(errno);
  if (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode)) return 0;
  uint32_t document = 0;
  if (tracks_documents() && (flags & UF_TRACKED_)) {
    uint32_t before;
    if (int e = read_guest_flags(host_path, fd, follow, &before, &document)) return e;
    if (!document) {
      if (int e = new_document_id(&document)) return e;
    } else if (flags == before) return 0;
  }
  if (flags == 0 && !g_macos_ssv) {
    int removed = fd >= 0 ? fremovexattr(fd, kFlagsAttr)
                          : follow ? removexattr(host_path, kFlagsAttr) : lremovexattr(host_path, kFlagsAttr);
    if (removed && g_ios_documents && errno != ENODATA && errno != ENOTSUP) return err(errno);
    return 0;
  }
  return write_flags(host_path, fd, follow, {flags, document});
}

namespace {
constexpr const char* kCrtimeAttr = "user.idroid.crtime";
}

static bool crtime_never_kept(const char* host_path) {
  return g_macos_ssv ? is_macos_sealed_host_path(host_path) : is_immutable_system_path(host_path);
}

static const char* crtime_policy_path(const char* host_path, int fd, char* buf, size_t len) {
  char proc[32];
  const char* link = nullptr;
  if (host_path && strncmp(host_path, "/proc/self/fd/", 14) == 0) {
    link = host_path;
  } else if (!host_path && fd >= 0) {
    path::format_proc_self_fd(proc, sizeof proc, fd);
    link = proc;
  }
  if (!link) return host_path;
  ssize_t n = readlink(link, buf, len - 1);
  if (n <= 0) return host_path;
  buf[n] = 0;
  return buf;
}

int set_guest_crtime(const char* host_path, int fd, int64_t sec, int64_t nsec, bool follow) {
  if (host_path ? is_macos_sealed_host_path(host_path) : is_macos_sealed_fd(fd)) return EROFS_;
  char name[4096];
  if (const char* p = crtime_policy_path(host_path, fd, name, sizeof name); p && crtime_never_kept(p)) return 0;
  struct ::stat st;
  int r = fd >= 0 ? fstat(fd, &st) : (follow ? stat(host_path, &st) : lstat(host_path, &st));
  if (r != 0) return err(errno);
  if (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode)) return 0;
  int64_t v[2] = {sec, nsec};
  r = fd >= 0 ? fsetxattr(fd, kCrtimeAttr, v, sizeof v, 0)
              : (follow ? setxattr(host_path, kCrtimeAttr, v, sizeof v, 0)
                        : lsetxattr(host_path, kCrtimeAttr, v, sizeof v, 0));
  if (r != 0 && errno != ENOTSUP && errno != EOPNOTSUPP) return err(errno);
  return 0;
}

bool get_guest_crtime(const char* host_path, int fd, bool follow, int64_t* sec, int64_t* nsec) {
  char name[4096];
  const char* p = crtime_policy_path(host_path, fd, name, sizeof name);
  if (!p && fd < 0) return false;
  if (p && crtime_never_kept(p)) return false;
  int64_t v[2];
  ssize_t n;
  if (fd >= 0) {
    n = fgetxattr(fd, kCrtimeAttr, v, sizeof v);
    struct ::stat st;
    if (n < 0 && errno == EBADF && fstat(fd, &st) == 0 && !S_ISLNK(st.st_mode)) {
      char proc[32];
      path::format_proc_self_fd(proc, sizeof proc, fd);
      n = getxattr(proc, kCrtimeAttr, v, sizeof v);
    }
  } else {
    n = follow ? getxattr(host_path, kCrtimeAttr, v, sizeof v) : lgetxattr(host_path, kCrtimeAttr, v, sizeof v);
  }
  if (n != static_cast<ssize_t>(sizeof v)) return false;
  *sec = v[0];
  *nsec = v[1];
  return true;
}

int set_guest_acl(const char* host_path, int fd, bool follow, const void* data, size_t len) {
  if (len > kAclMaxSize) return EINVAL_;
  if (host_path ? is_macos_sealed_host_path(host_path) : is_macos_sealed_fd(fd)) return EROFS_;
  char name[4096];
  if (const char* p = crtime_policy_path(host_path, fd, name, sizeof name); p && crtime_never_kept(p)) return 0;
  struct ::stat st;
  int r = fd >= 0 ? fstat(fd, &st) : (follow ? stat(host_path, &st) : lstat(host_path, &st));
  if (r != 0) return err(errno);
  if (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode)) return 0;
  if (len == 0) {
    r = fd >= 0 ? fremovexattr(fd, kAclAttr)
                : (follow ? removexattr(host_path, kAclAttr) : lremovexattr(host_path, kAclAttr));
    if (r != 0 && fd >= 0 && errno == EBADF) {
      char proc[32];
      path::format_proc_self_fd(proc, sizeof proc, fd);
      r = removexattr(proc, kAclAttr);
    }
    if (r != 0 && (errno == ENODATA || errno == ENOTSUP || errno == EOPNOTSUPP)) return 0;
  } else if (fd >= 0) {
    r = fsetxattr(fd, kAclAttr, data, len, 0);
    if (r != 0 && errno == EBADF) {
      char proc[32];
      path::format_proc_self_fd(proc, sizeof proc, fd);
      r = setxattr(proc, kAclAttr, data, len, 0);
    }
  } else {
    r = follow ? setxattr(host_path, kAclAttr, data, len, 0)
               : lsetxattr(host_path, kAclAttr, data, len, 0);
  }
  if (r != 0 && errno != ENOTSUP && errno != EOPNOTSUPP) return err(errno);
  return 0;
}

ssize_t get_guest_acl(const char* host_path, int fd, bool follow, void* data, size_t cap) {
  if (cap < kFilesecHeader) return 0;
  char name[4096];
  const char* p = crtime_policy_path(host_path, fd, name, sizeof name);
  if (!p && fd < 0) return 0;
  if (p && crtime_never_kept(p)) return 0;
  ssize_t n;
  if (fd >= 0) {
    n = fgetxattr(fd, kAclAttr, data, cap);
    if (n < 0 && errno == EBADF) {
      struct ::stat st;
      if (fstat(fd, &st) == 0 && !S_ISLNK(st.st_mode)) {
        char proc[32];
        path::format_proc_self_fd(proc, sizeof proc, fd);
        n = getxattr(proc, kAclAttr, data, cap);
      }
    }
  } else {
    n = follow ? getxattr(host_path, kAclAttr, data, cap) : lgetxattr(host_path, kAclAttr, data, cap);
  }
  if (n < static_cast<ssize_t>(kFilesecHeader)) return 0;
  uint32_t magic, count;
  memcpy(&magic, data, 4);
  memcpy(&count, static_cast<const uint8_t*>(data) + 36, 4);
  const size_t whole = filesec_size(magic, count);
  if (!whole || count == kFilesecNoAcl || whole > cap || static_cast<size_t>(n) != whole) return 0;
  return n;
}

void lower_guest_crtime(const char* host_path, int fd, const struct ::timespec& old_ctime, bool follow) {
  struct ::stat st;
  int r = fd >= 0 ? fstat(fd, &st) : (follow ? stat(host_path, &st) : lstat(host_path, &st));
  if (r != 0 || (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode))) return;
  int64_t sec, nsec;
  if (!get_guest_crtime(host_path, fd, follow, &sec, &nsec)) {
    sec = old_ctime.tv_sec;
    nsec = old_ctime.tv_nsec;
  }
  if (st.st_mtim.tv_sec < sec || (st.st_mtim.tv_sec == sec && st.st_mtim.tv_nsec < nsec))
    set_guest_crtime(host_path, fd, st.st_mtim.tv_sec, st.st_mtim.tv_nsec, follow);
}

bool g_macos_ssv = false;
bool g_ios_documents = false;

bool is_macos_sealed_guest_path(const char* guest_path) {
  if (!g_macos_ssv || !guest_path) return false;
  auto pfx = [&](const char* s, size_t len) {
    return strncmp(guest_path, s, len) == 0 && (guest_path[len] == 0 || guest_path[len] == '/');
  };
  return (pfx("/System", 7) && !pfx("/System/Volumes/Data", 20) &&
          !pfx("/System/Volumes/Hardware", 24) &&
          !pfx("/System/Library/Caches", 22) &&
          !pfx("/System/Library/Assets", 22) &&
          !pfx("/System/Library/PreinstalledAssets", 34) &&
          !pfx("/System/Library/AssetsV2", 24) &&
          !pfx("/System/Library/PreinstalledAssetsV2", 36) &&
          !pfx("/System/Library/CoreServices/CoreTypes.bundle/Contents/Library", 62) &&
          !pfx("/System/Library/Speech", 22)) ||
         (pfx("/usr", 4) && !pfx("/usr/local", 10) &&
          !pfx("/usr/libexec/cups", 17) &&
          !pfx("/usr/share/snmp", 15)) ||
         pfx("/bin", 4) || pfx("/sbin", 5);
}

bool is_macos_sealed_host_path(const char* host_path) {
  if (!g_macos_ssv || !host_path) return false;
  const char* root = path::root();
  size_t rl = path::root_len();
  if (!rl || strncmp(host_path, root, rl) != 0) return false;
  const char* rel = host_path + rl;
  return rel[0] == '/' && is_macos_sealed_guest_path(rel);
}

bool is_macos_sealed_fd(int fd) {
  if (!g_macos_ssv || fd < 0) return false;
  char proc[32], buf[4096];
  path::format_proc_self_fd(proc, sizeof proc, fd);
  ssize_t n = readlink(proc, buf, sizeof buf - 1);
  if (n <= 0) return false;
  buf[n] = 0;
  return is_macos_sealed_host_path(buf);
}

void whole_second_times(struct ::stat& st) {
  st.st_atim.tv_nsec = 0;
  st.st_mtim.tv_nsec = 0;
  st.st_ctim.tv_nsec = 0;
}

void sealed_volume_times(const char* host_path, struct ::stat& st) {
  if (is_macos_sealed_host_path(host_path)) whole_second_times(st);
}

bool (*g_read_only_folders)() = nullptr;
bool (*g_on_attached_volume)(const char* host_path) = nullptr;
void (*g_set_symlink_mode)(uint64_t dev, uint64_t ino, uint16_t mode) = nullptr;
bool (*g_get_symlink_mode)(uint64_t dev, uint64_t ino, uint16_t* mode) = nullptr;
void (*g_forget_symlink_mode)(uint64_t dev, uint64_t ino) = nullptr;

static bool is_system_tree_host_path(const char* host_path) {
  if (!host_path) return false;
  const char* root = path::root();
  const size_t rl = path::root_len();
  if (!rl || strncmp(host_path, root, rl) != 0) return false;
  const char* rel = host_path + rl;
  if (rel[0] != '/') return false;
  if (g_macos_ssv) return is_macos_sealed_guest_path(rel);
  auto match = [&](const char* prefix, size_t n) {
    return strncmp(rel, prefix, n) == 0 && (rel[n] == 0 || rel[n] == '/');
  };
  if (match("/usr/local", 10)) return false;
  return match("/System", 7) || match("/usr", 4) || match("/bin", 4) || match("/sbin", 5);
}

bool is_read_only_host_path(const char* host_path) {
  return host_path && (is_system_tree_host_path(host_path) || is_macos_sealed_host_path(host_path) ||
                       (g_on_attached_volume && g_on_attached_volume(host_path)));
}

bool is_read_only_fd(int fd) {
  if (fd < 0) return false;
  char proc[32], buf[4096];
  path::format_proc_self_fd(proc, sizeof proc, fd);
  const ssize_t n = readlink(proc, buf, sizeof buf - 1);
  if (n <= 0) return false;
  buf[n] = 0;
  if (is_read_only_host_path(buf)) return true;
  return g_read_only_folders && g_read_only_folders() && g_on_attached_volume &&
         g_on_attached_volume(buf);
}

int read_guest_flags(const char* host_path, int fd, bool follow, uint32_t* flags,
                     uint32_t* document, bool finish, bool* readable) {
  if (readable) *readable = true;
  *flags = 0;
  if (document) *document = 0;
  char fd_buf[4096], proc[32];
  const char* p = host_path;
  if (fd >= 0) {
    path::format_proc_self_fd(proc, sizeof proc, fd);
    if (!p) {
      ssize_t n = readlink(proc, fd_buf, sizeof fd_buf - 1);
      if (n > 0) {
        fd_buf[n] = 0;
        p = fd_buf;
      }
    }
  }
  if (p && is_macos_sealed_host_path(p)) {
    *flags = 0x00080000u;
    return 0;
  }
  if (p && is_immutable_system_path(p)) return 0;
  auto read = [&](const char* key, void* data, size_t size) -> ssize_t {
    if (fd < 0) return follow ? getxattr(host_path, key, data, size) : lgetxattr(host_path, key, data, size);
    ssize_t n = fgetxattr(fd, key, data, size);
    if (n >= 0 || errno != EBADF) return n;
    struct ::stat st;
    if (fstat(fd, &st)) return -1;
    if (S_ISREG(st.st_mode) || S_ISDIR(st.st_mode)) return getxattr(proc, key, data, size);
    errno = ENODATA;
    return -1;
  };
  SaveFlags record;
  ssize_t n = read(kFlagsAttr, &record, sizeof record);
  if (n < 0 && errno == EACCES && fd >= 0 && (finish || document)) {
    char names[4096];
    ssize_t bytes = listxattr(proc, names, sizeof names);
    if (bytes < 0) return err(errno);
    for (const char* key = names; key < names + bytes; key += strlen(key) + 1)
      if (!strcmp(key, kFlagsAttr)) return EACCES_;
    if (readable) *readable = false;
    return 0;
  }
  if (n < 0) return errno == ENODATA ? 0 : err(errno);
  if (n == sizeof(uint32_t)) {
    *flags = record.before.flags;
    if (!document || !g_macos_ssv || !(*flags & UF_TRACKED_)) return 0;
    uint32_t old;
    n = read(kDocumentAttr, &old, sizeof old);
    if (n < 0) return errno == ENODATA ? 0 : err(errno);
    if (n != sizeof old || !old) return EIO_;
    *document = old;
    return 0;
  }
  bool staged = n == sizeof record;
  if (!staged && n != sizeof(FileFlags)) return EIO_;
  FileFlags value = record.before;
  if (staged) {
    if (fd < 0) {
      int pin = open(host_path, O_PATH | O_CLOEXEC | (follow ? 0 : O_NOFOLLOW));
      if (pin < 0) return err(errno);
      int e = read_guest_flags(nullptr, pin, true, flags, document, finish, readable);
      close(pin);
      return e;
    }
    struct ::stat st;
    if (fstat(fd, &st)) return err(errno);
    SaveFlags now{};
    if (st.st_nlink) {
      if (int e = save_name(proc, now)) return e;
    }
    if (!st.st_nlink || now.dev != record.dev || now.parent != record.parent ||
        strncmp(now.name, record.name, sizeof now.name)) value = record.after;
  }
  if (!!(value.flags & UF_TRACKED_) != !!value.id) return EIO_;
  if (staged && finish) {
    if (int e = write_flags(proc, -1, true, value)) return e;
  }
  *flags = value.flags;
  if (document) *document = value.id;
  return 0;
}

uint32_t get_guest_flags(const char* host_path, int fd, bool follow, uint32_t* document) {
  uint32_t flags;
  read_guest_flags(host_path, fd, follow, &flags, document);
  return flags;
}

Owner default_owner(const char* host_path, int fd) {
  constexpr uint32_t kUser = 501, kStaff = 20;
  const Owner user{kUser, g_macos_ssv ? kStaff : kUser};
  char buf[4096];
  const bool through_fd = host_path && strncmp(host_path, "/proc/self/fd/", 14) == 0;
  if (!host_path || through_fd) {
    char link[64];
    if (!through_fd) path::format_proc_self_fd(link, sizeof link, fd);
    ssize_t n = readlink(through_fd ? host_path : link, buf, sizeof buf - 1);
    if (n <= 0) return {0, 0};
    buf[n] = 0;
    host_path = buf;
  }
  const size_t rl = path::root_len();
  const char* p = (rl > 1 && strncmp(host_path, path::root(), rl) == 0 &&
                   (host_path[rl] == '/' || !host_path[rl]))
                      ? host_path + rl
                      : host_path;
  constexpr uint32_t kAdmin = 80;
  if (g_macos_ssv && (!strcmp(p, "/Applications") || !strcmp(p, "/Applications/")))
    return {0, kAdmin};
  for (const char* s = strchr(p, '/'); s; s = strchr(s + 1, '/')) {
    if (s[1] == 'p' && strncmp(s, "/private/var/", 13) == 0) {
      if (strncmp(s + 13, "mobile", 6) == 0 && (s[19] == 0 || s[19] == '/')) return user;
      if (strncmp(s + 13, "jb/var/mobile", 13) == 0 && (s[26] == 0 || s[26] == '/')) return user;
    } else if (s[1] == 'U' && strncmp(s, "/Users/", 7) == 0 && s[7] != 0 &&
               !(strncmp(s + 7, "Shared", 6) == 0 && (s[13] == 0 || s[13] == '/'))) {
      return user;
    }
  }
  return {0, 0};
}

static Owner link_owner(const char* host_path, int fd) {
  char buf[path::kMax];
  const bool through_fd = host_path && strncmp(host_path, "/proc/self/fd/", 14) == 0;
  if (!host_path || through_fd) {
    char link[64];
    if (!through_fd) path::format_proc_self_fd(link, sizeof link, fd);
    ssize_t n = readlink(through_fd ? host_path : link, buf, sizeof buf - 1);
    if (n <= 0) return default_owner(host_path, fd);
    buf[n] = 0;
    host_path = buf;
  }
  const char* slash = strrchr(host_path, '/');
  if (!slash) return default_owner(host_path, -1);
  char parent[path::kMax];
  const size_t length = slash == host_path ? 1 : static_cast<size_t>(slash - host_path);
  if (length >= sizeof parent) return default_owner(host_path, -1);
  memcpy(parent, host_path, length);
  parent[length] = 0;
  uint32_t own[2];
  if (lgetxattr(parent, kOwnerAttr, own, sizeof own) == sizeof own) return {own[0], own[1]};
  return default_owner(parent, -1);
}

static bool in_app_bundles(const char* host_path) {
  static constexpr char kApps[] = "/private/var/containers/Bundle/Application/";
  const size_t root = path::root_len() > 1 ? path::root_len() : 0;
  return !strncmp(host_path, path::root(), root) && !strncmp(host_path + root, kApps, sizeof kApps - 1);
}

int app_bundle_denies(const char* host_path, uint32_t euid, uint32_t egid, bool existing) {
  constexpr uint32_t kMobile = 501;
  if (euid != kMobile || !in_app_bundles(host_path)) return 0;
  struct ::stat st;
  if (existing && lstat(host_path, &st) != 0) return 0;
  char parent[path::kMax];
  const size_t length = static_cast<size_t>(strrchr(host_path, '/') - host_path);
  if (length >= sizeof parent) return 0;
  memcpy(parent, host_path, length);
  parent[length] = 0;
  if (stat(parent, &st) != 0) return 0;
  apply_guest_mode(st, parent, -1);
  const int shift = st.st_uid == euid ? 6 : st.st_gid == egid ? 3 : 0;
  return ((st.st_mode >> shift) & 3) == 3 ? 0 : EACCES_;
}

int app_bundle_denies_rename(const char* from, const char* to, uint32_t euid, uint32_t egid) {
  if (!in_app_bundles(from) && !in_app_bundles(to)) return 0;
  struct ::stat st;
  if (lstat(from, &st) != 0) return 0;
  if (int e = app_bundle_denies(from, euid, egid, true)) return e;
  return app_bundle_denies(to, euid, egid, false);
}

int set_owner(const char* host_path, int fd, uint32_t uid, uint32_t gid, bool follow, bool is_new) {
  if (host_path ? is_read_only_host_path(host_path) : is_read_only_fd(fd)) return EROFS_;
  uint32_t v[2] = {uid, gid};
  const Owner def = default_owner(host_path, fd);
  int r;
  if (uid == def.uid && gid == def.gid && (uid == 0 || !g_macos_ssv)) {
    if (is_new) return 0;
    r = fd >= 0 ? fremovexattr(fd, kOwnerAttr)
                : (follow ? removexattr(host_path, kOwnerAttr) : lremovexattr(host_path, kOwnerAttr));
    if (r != 0 && errno == ENODATA) return 0;
  } else {
    r = fd >= 0 ? fsetxattr(fd, kOwnerAttr, v, 8, 0)
                : (follow ? setxattr(host_path, kOwnerAttr, v, 8, 0) : lsetxattr(host_path, kOwnerAttr, v, 8, 0));
  }
  if (r != 0 && errno == EPERM) {
    struct ::stat st;
    int sr = fd >= 0 ? fstat(fd, &st) : (follow ? stat(host_path, &st) : lstat(host_path, &st));
    if (sr == 0 && !S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode)) return 0;
    errno = EPERM;
  }
  if (r != 0 && errno != ENOTSUP && errno != EOPNOTSUPP) return err(errno);
  return 0;
}

static ssize_t open_file_xattr(int fd, const char* key, void* data, size_t size) {
  ssize_t n = fgetxattr(fd, key, data, size);
  if (n >= 0 || errno != EBADF) return n;
  char proc[32];
  path::format_proc_self_fd(proc, sizeof proc, fd);
  return getxattr(proc, key, data, size);
}

void apply_guest_mode(struct ::stat& st, const char* host_path, int fd, bool follow,
                      bool need_owner, bool need_mode) {
  const bool immutable = host_path && is_immutable_system_path(host_path);
  if (!immutable && host_path && st.st_nlink && S_ISREG(st.st_mode)) {
    const size_t rl = path::root_len();
    const char* rel = (rl > 1 && strncmp(host_path, path::root(), rl) == 0 &&
                       (host_path[rl] == '/' || !host_path[rl]))
                          ? host_path + rl
                          : host_path;
    for (const char* b = strchr(rel, 'B'); b; b = strchr(b + 1, 'B')) {
      if (b > rel && b[-1] == '/' && strncmp(b, "Blobs/.idroid/", 14) == 0) {
        uint32_t links;
        ssize_t n = fd >= 0 ? open_file_xattr(fd, kBlobLinks, &links, sizeof links)
                            : lgetxattr(host_path, kBlobLinks, &links, sizeof links);
        if (n == sizeof links) st.st_nlink = links;
        break;
      }
    }
  }
  if (!need_owner && !need_mode) return;
  if (is_devpts(st)) {
    const unsigned ptn = minor(st.st_rdev);
    if (need_owner) {
      if (proc::pty_ids) {
        uint32_t u = 0, g = 4;
        proc::pty_ids(ptn, &u, &g);
        st.st_uid = u;
        st.st_gid = g;
      } else if (proc::pty_owner) {
        st.st_uid = proc::pty_owner(ptn);
        st.st_gid = proc::pty_gid ? proc::pty_gid(ptn) : 4;
      }
    }
    uint16_t m = 0;
    if (need_mode && proc::pty_mode && proc::pty_mode(ptn, &m))
      st.st_mode = (st.st_mode & S_IFMT) | (m & 07777);
    return;
  }
  if (immutable) {
    if (need_owner) {
      st.st_uid = st.st_gid = 0;
      if (st.st_mode & (S_ISUID | S_ISGID)) {
        uint32_t own[2];
        ssize_t on = getxattr(host_path, kOwnerAttr, own, sizeof own);
        if (on == sizeof own) {
          st.st_uid = own[0];
          st.st_gid = own[1];
        }
      }
    }
    return;
  }
  if (need_owner) {
    uint32_t own[2];
    ssize_t on = fd >= 0 ? open_file_xattr(fd, kOwnerAttr, own, 8)
                         : (follow ? getxattr(host_path, kOwnerAttr, own, 8) : lgetxattr(host_path, kOwnerAttr, own, 8));
    if (on == 8) {
      st.st_uid = own[0];
      st.st_gid = own[1];
    } else {
      const Owner def = (S_ISLNK(st.st_mode) || S_ISSOCK(st.st_mode) || S_ISFIFO(st.st_mode))
                            ? link_owner(host_path, fd)
                            : default_owner(host_path, fd);
      st.st_uid = def.uid;
      st.st_gid = def.gid;
    }
  }
  if (!need_mode) return;
  if (S_ISLNK(st.st_mode)) {
    if (g_get_symlink_mode) {
      uint16_t v = 0;
      if (g_get_symlink_mode(st.st_dev, st.st_ino, &v))
        st.st_mode = (st.st_mode & S_IFMT) | (v & 07777);
    }
    return;
  }
  uint16_t v;
  ssize_t n = fd >= 0 ? open_file_xattr(fd, kModeAttr, &v, 2)
                      : (follow ? getxattr(host_path, kModeAttr, &v, 2) : lgetxattr(host_path, kModeAttr, &v, 2));
  if (n == 2) st.st_mode = (st.st_mode & S_IFMT) | (v & 07777);
}
}
