// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <sys/types.h>
#include <cerrno>
#include <cstdint>
#include <time.h>

namespace idroid::darwin {

enum : int {
  EPERM_ = 1, ENOENT_ = 2, ESRCH_ = 3, EINTR_ = 4, EIO_ = 5, E2BIG_ = 7, EBADF_ = 9, ECHILD_ = 10,
  EDEADLK_ = 11, ENOMEM_ = 12, EACCES_ = 13, EFAULT_ = 14, EBUSY_ = 16, EEXIST_ = 17, EXDEV_ = 18,
  ENODEV_ = 19, ENXIO_ = 6, ENOTDIR_ = 20, EISDIR_ = 21, EINVAL_ = 22, EMFILE_ = 24, ENOTTY_ = 25, ENOSPC_ = 28,
  ESPIPE_ = 29, EROFS_ = 30, EPIPE_ = 32, ERANGE_ = 34, EAGAIN_ = 35, EINPROGRESS_ = 36,
  EALREADY_ = 37, ENOTSOCK_ = 38, ENOPROTOOPT_ = 42, EPROTONOSUPPORT_ = 43,
  ENOTSUP_ = 45, EAFNOSUPPORT_ = 47, EADDRNOTAVAIL_ = 49, ENOTCONN_ = 57, ETIMEDOUT_ = 60,
  ECONNREFUSED_ = 61, ELOOP_ = 62, ENAMETOOLONG_ = 63, ENOTEMPTY_ = 66, ENOLCK_ = 77,
  ENOSYS_ = 78, EOVERFLOW_ = 84, ECANCELED_ = 89, EIDRM_ = 90, ENOMSG_ = 91, ENOATTR_ = 93, EBADMSG_ = 94, EOPNOTSUPP_ = 102,
  EOWNERDEAD_ = 105,
};

int err(int linux_errno);

enum : int {
  O_RDONLY_ = 0, O_WRONLY_ = 1, O_RDWR_ = 2, O_ACCMODE_ = 3, O_NONBLOCK_ = 0x4,
  O_APPEND_ = 0x8, O_SHLOCK_ = 0x10, O_EXLOCK_ = 0x20, O_ASYNC_ = 0x40, O_NOFOLLOW_ = 0x100,
  O_CREAT_ = 0x200, O_TRUNC_ = 0x400, O_EXCL_ = 0x800, O_EVTONLY_ = 0x8000,
  O_NOCTTY_ = 0x20000, O_DIRECTORY_ = 0x100000, O_SYMLINK_ = 0x200000, O_DSYNC_ = 0x400000,
  O_CLOEXEC_ = 0x1000000, O_CLOFORK_ = 0x8000000, O_NOFOLLOW_ANY_ = 0x20000000,
};
int open_flags_to_linux(int darwin_flags, const char* host_path = nullptr);

enum : int {
  MAP_SHARED_ = 0x1, MAP_PRIVATE_ = 0x2, MAP_FIXED_ = 0x10, MAP_NORESERVE_ = 0x40,
  MAP_JIT_ = 0x800, MAP_ANON_ = 0x1000, MAP_UNIX03_ = 0x40000, MAP_TPRO_ = 0x80000,
};

inline constexpr int AT_FDCWD_ = -2;
inline constexpr int AT_EACCESS_ = 0x10;
inline constexpr int AT_SYMLINK_NOFOLLOW_ = 0x20;
inline constexpr int AT_SYMLINK_FOLLOW_ = 0x40;
inline constexpr int AT_SYMLINK_NOFOLLOW_ANY_ = 0x800;
inline constexpr int AT_REMOVEDIR_ = 0x80;
inline constexpr uint32_t AT_STAT_FLAGS_ = 0xae20;
inline constexpr uint32_t AT_ATTR_FLAGS_ = 0xa820;
inline constexpr int AT_REMOVEDIR_DATALESS_ = 0x100;

inline constexpr int kSbMax = 8 * 1024 * 1024;

inline constexpr uint32_t kFilesecMagic = 0x012cc16du;
inline constexpr size_t kFilesecHeader = 44;
inline constexpr uint32_t kFilesecNoAcl = 0xffffffffu;
inline constexpr uint32_t kAclMaxEntries = 128;
inline constexpr size_t kAclEntrySize = 24;
inline size_t filesec_size(uint32_t magic, uint32_t count) {
  if (magic != kFilesecMagic) return 0;
  if (count == kFilesecNoAcl) return kFilesecHeader;
  return count > kAclMaxEntries ? 0 : kFilesecHeader + count * kAclEntrySize;
}
inline constexpr char kAclAttr[] = "user.com.apple.system.Security";
inline constexpr size_t kAclMaxSize = kFilesecHeader + kAclMaxEntries * kAclEntrySize;

struct timespec_ { int64_t sec; int64_t nsec; };
struct stat64_ {
  int32_t dev;
  uint16_t mode;
  uint16_t nlink;
  uint64_t ino;
  uint32_t uid;
  uint32_t gid;
  int32_t rdev;
  int32_t pad0;
  timespec_ atime, mtime, ctime, birthtime;
  int64_t size;
  int64_t blocks;
  int32_t blksize;
  uint32_t flags;
  uint32_t gen;
  int32_t lspare;
  int64_t qspare[2];
};
static_assert(sizeof(stat64_) == 144);

}

struct stat;
struct rusage;
namespace idroid::darwin {
void stat_from_linux(const struct ::stat& in, stat64_* out);
void rusage_from_linux(const struct ::rusage& in, void* out);
inline constexpr char kModeAttr[] = "user.idroid.mode";
inline constexpr char kBlobLinks[] = "user.idroid.bloblinks";
int32_t dev_from_linux(uint64_t dev);

int set_guest_mode(const char* host_path, int fd, uint32_t mode, bool follow = true);
void apply_guest_mode(struct ::stat& st, const char* host_path, int fd, bool follow = true,
                      bool need_owner = true, bool need_mode = true);
struct Owner {
  uint32_t uid, gid;
};
Owner default_owner(const char* host_path, int fd = -1);
int set_owner(const char* host_path, int fd, uint32_t uid, uint32_t gid, bool follow = true, bool is_new = false);
int app_bundle_denies(const char* host_path, uint32_t euid, uint32_t egid, bool existing);
int app_bundle_denies_rename(const char* from, const char* to, uint32_t euid, uint32_t egid);
inline constexpr uint32_t UF_TRACKED_ = 0x40;
int set_guest_flags(const char* host_path, int fd, uint32_t flags, bool follow = true);
int compare_guest_flags(const char* file, uint32_t uid, uint32_t owner, uint32_t expected,
                        uint32_t desired, uint32_t* actual);
bool absent_guest_flags(const char* host_path);
int stage_guest_flags(const char* proc, uint32_t flags, uint32_t id, uint32_t next);
int read_guest_flags(const char* host_path, int fd, bool follow, uint32_t* flags,
                     uint32_t* document, bool finish = false, bool* readable = nullptr);
uint32_t get_guest_flags(const char* host_path, int fd, bool follow = true, uint32_t* document = nullptr);
int set_guest_crtime(const char* host_path, int fd, int64_t sec, int64_t nsec, bool follow = true);
bool get_guest_crtime(const char* host_path, int fd, bool follow, int64_t* sec, int64_t* nsec);
int set_guest_acl(const char* host_path, int fd, bool follow, const void* data, size_t len);
ssize_t get_guest_acl(const char* host_path, int fd, bool follow, void* data, size_t cap);
void lower_guest_crtime(const char* host_path, int fd, const struct ::timespec& old_ctime, bool follow = true);
extern bool g_macos_ssv;
extern bool g_ios_documents;
inline bool tracks_documents() { return g_macos_ssv || g_ios_documents; }
bool is_macos_sealed_guest_path(const char* guest_path);
bool is_macos_sealed_host_path(const char* host_path);
bool is_macos_sealed_fd(int fd);
void whole_second_times(struct ::stat& st);
void sealed_volume_times(const char* host_path, struct ::stat& st);
bool is_read_only_host_path(const char* host_path);
bool is_read_only_fd(int fd);
extern bool (*g_read_only_folders)();
extern bool (*g_on_attached_volume)(const char* host_path);
extern void (*g_set_symlink_mode)(uint64_t dev, uint64_t ino, uint16_t mode);
extern bool (*g_get_symlink_mode)(uint64_t dev, uint64_t ino, uint16_t* mode);
extern void (*g_forget_symlink_mode)(uint64_t dev, uint64_t ino);

}
