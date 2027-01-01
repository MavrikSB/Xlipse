// SPDX-License-Identifier: GPL-3.0-or-later

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

#include "codesign_der.h"
#include "codesign_parse.h"
#include "darwin.h"
#include "identity.h"
#include "lock.h"
#include "log.h"
#include "path.h"
#include "pidfd.h"
#include "proc.h"
#include "trap.h"

#ifndef MADV_WIPEONFORK
#define MADV_WIPEONFORK 18
#endif

namespace idroid::trap {
namespace {

namespace d = idroid::darwin;

struct FileId {
  uint64_t dev, ino, size;
  int64_t mtime_ns;
  bool operator==(const FileId& o) const {
    return dev == o.dev && ino == o.ino && size == o.size && mtime_ns == o.mtime_ns;
  }
};

FileId file_id(const struct stat& st) {
  return {static_cast<uint64_t>(st.st_dev), static_cast<uint64_t>(st.st_ino),
          static_cast<uint64_t>(st.st_size),
          static_cast<int64_t>(st.st_mtim.tv_sec) * 1000000000 + st.st_mtim.tv_nsec};
}

struct Sig {
  codesign_parse::ParsedSig parsed;
  uint32_t hash;
  uint32_t path_off;
  uint32_t ents_off;
  uint32_t der_off;
  FileId file;
};

constexpr int kCache = 512;
constexpr size_t kCacheMapBytes = 4u << 20;

struct CacheState {
  int next;
  int count;
  uint32_t pool_used;
  Sig slots[kCache];
  uint8_t pool[1];
};

constexpr size_t kPoolCap = kCacheMapBytes - offsetof(CacheState, pool);
static_assert(kPoolCap >= (3u << 20), "codesign pool too small");

Lock g_sig_mu;
CacheState* g_state;
bool g_cache_mmap;
bool g_cache_wipe_on_fork;

CacheState* ensure_cache() {
  if (g_state) return g_state;
  void* p = mmap(nullptr, kCacheMapBytes, PROT_READ | PROT_WRITE,
                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (p != MAP_FAILED) {
    g_cache_mmap = true;
    g_cache_wipe_on_fork = (madvise(p, kCacheMapBytes, MADV_WIPEONFORK) == 0);
    g_state = static_cast<CacheState*>(p);
    return g_state;
  }
  g_cache_mmap = false;
  g_cache_wipe_on_fork = false;
  g_state = static_cast<CacheState*>(calloc(1, kCacheMapBytes));
  return g_state;
}

void reset_cache_locked(CacheState* st) {
  if (!st) return;
  if (g_cache_mmap && madvise(st, kCacheMapBytes, MADV_DONTNEED) == 0) return;
  st->next = 0;
  st->count = 0;
  st->pool_used = 0;
}

size_t align8(size_t n) { return (n + 7u) & ~size_t{7}; }

uint32_t alloc_in_pool(CacheState* st, const void* src, size_t len) {
  if (!src || len == 0) return 0;
  const size_t base = st->pool_used ? align8(st->pool_used) : 8u;
  if (len > kPoolCap || base > kPoolCap - len) return 0;
  memcpy(st->pool + base, src, len);
  st->pool_used = static_cast<uint32_t>(base + len);
  return static_cast<uint32_t>(base);
}

const char* sig_path(const CacheState* st, const Sig& s) {
  return s.path_off ? reinterpret_cast<const char*>(st->pool + s.path_off) : nullptr;
}

const uint8_t* sig_ents(const CacheState* st, const Sig& s) {
  return s.ents_off ? (st->pool + s.ents_off) : nullptr;
}

const uint8_t* sig_der(const CacheState* st, const Sig& s) {
  return s.der_off ? (st->pool + s.der_off) : nullptr;
}

uint32_t path_hash(const char* s) {
  uint32_t h = 2166136261u;
  for (const auto* p = reinterpret_cast<const unsigned char*>(s); *p; ++p)
    h = (h ^ *p) * 16777619u;
  return h;
}

struct SigFd {
  int fd = -1;
  bool owned = false;
  int err = 0;
  ~SigFd() {
    if (owned && fd >= 0) close(fd);
  }
  SigFd(int f, bool own, int e) : fd(f), owned(own), err(e) {}
  SigFd(SigFd&& o) noexcept : fd(o.fd), owned(o.owned), err(o.err) {
    o.fd = -1;
    o.owned = false;
  }
  SigFd& operator=(SigFd&& o) noexcept {
    if (this != &o) {
      if (owned && fd >= 0) close(fd);
      fd = o.fd;
      owned = o.owned;
      err = o.err;
      o.fd = -1;
      o.owned = false;
    }
    return *this;
  }
  SigFd(const SigFd&) = delete;
  SigFd& operator=(const SigFd&) = delete;
};

SigFd open_image(const proc::ExecImage& img, const FileId& want) {
  if (img.fd < 0 || img.host_pid <= 0) return {-1, false, EBADF};
  if (img.host_pid == getpid()) {
    struct stat st;
    if (fstat(img.fd, &st) != 0) return {-1, false, errno ? errno : EIO};
    if (want.ino != 0 && !(file_id(st) == want)) return {-1, false, ENOENT};
    return {img.fd, false, 0};
  }
  int fd = pidfd::duplicate(img.host_pid, img.fd);
  int open_err = errno;
  if (fd < 0) {
    char p[64];
    path::format_proc_pid_fd(p, sizeof p, img.host_pid, img.fd);
    fd = open(p, O_RDONLY | O_CLOEXEC);
    open_err = errno;
  }
  if (fd < 0) return {-1, false, open_err ? open_err : EIO};
  struct stat st;
  if (fstat(fd, &st) != 0) {
    const int e = errno ? errno : EIO;
    close(fd);
    return {-1, false, e};
  }
  if (want.ino != 0 && !(file_id(st) == want)) {
    close(fd);
    return {-1, false, ENOENT};
  }
  return {fd, true, 0};
}

Sig* find(CacheState* st, uint32_t h, const char* guest_path, const FileId& file) {
  for (int i = 0; i < st->count; ++i) {
    Sig& c = st->slots[i];
    const char* p = sig_path(st, c);
    if (c.hash == h && c.file == file && p && strcmp(p, guest_path) == 0) return &c;
  }
  return nullptr;
}

SigFd acquire_sig_fd(const char* guest_path, const proc::ExecImage* img, const FileId& want) {
  if (img && img->fd >= 0 && img->host_pid == getpid()) {
    SigFd self_fd = open_image(*img, want);
    if (self_fd.fd >= 0) return self_fd;
  }
  int open_err = 0;
  char hp[path::kMax];
  if (path::resolve_real(guest_path, true, hp) == 0) {
    int fd = open(hp, O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
      struct stat st;
      if (want.ino == 0 || (fstat(fd, &st) == 0 && file_id(st) == want)) return {fd, true, 0};
      close(fd);
    } else {
      open_err = errno;
    }
  }
  if (img && want.ino) {
    SigFd img_fd = open_image(*img, want);
    if (img_fd.fd >= 0) return img_fd;
    if (!open_err) open_err = img_fd.err;
  }
  return {-1, false, open_err ? open_err : EIO};
}

Sig* sig_of(const char* guest_path, const proc::ExecImage* img = nullptr, int* err_out = nullptr) {
  if (err_out) *err_out = 0;
  CacheState* cache = ensure_cache();
  const uint32_t h = path_hash(guest_path);
  const FileId ran = img ? FileId{img->dev, img->ino, img->size, img->mtime_ns} : FileId{};
  if (ran.ino)
    if (Sig* c = find(cache, h, guest_path, ran)) return c;
  char hp[path::kMax];
  const bool resolved = path::resolve_real(guest_path, true, hp) == 0;
  struct stat st;
  FileId now = {};
  if (resolved && stat(hp, &st) == 0) now = file_id(st);
  SigFd sfd(-1, false, 0);
  if (ran.ino && !(ran == now)) {
    sfd = open_image(*img, ran);
    if (sfd.fd >= 0) now = ran;
    else
      ILOG(kMissing, "csops: %s was replaced, and the old file host pid %d runs cannot be read",
           guest_path, img->host_pid);
  }
  if (sfd.fd < 0) {
    if (now.ino) {
      if (Sig* c = find(cache, h, guest_path, now)) return c;
    }
    if (img && img->fd >= 0 && img->host_pid == getpid() && now.ino) {
      sfd = open_image(*img, now);
    }
    if (sfd.fd < 0 && resolved) {
      int fd = open(hp, O_RDONLY | O_CLOEXEC);
      if (fd >= 0) {
        sfd = SigFd(fd, true, 0);
        if (fstat(fd, &st) == 0) now = file_id(st);
      } else {
        sfd.err = errno;
      }
    }
  }
  if (sfd.fd < 0) {
    if (err_out) *err_out = sfd.err ? sfd.err : (resolved ? EIO : ENOENT);
    return nullptr;
  }
  codesign_parse::ParsedSig tmp{};
  codesign_parse::parse_macho_signature(sfd.fd, &tmp, false,
                                        false);
  const size_t path_len = strlen(guest_path) + 1;
  codesign_parse::add_der_entitlements(&tmp, align8(path_len) < kPoolCap ? kPoolCap - align8(path_len) : 0);
  const size_t need = align8(path_len) + align8(tmp.ents_len) + align8(tmp.der_len);
  const size_t used = cache->pool_used ? align8(cache->pool_used) : 8u;
  if (need <= kPoolCap && used > kPoolCap - need) {
    reset_cache_locked(cache);
  }
  const int idx = cache->next++ % kCache;
  if (cache->count < kCache) ++cache->count;
  Sig& s = cache->slots[idx];
  s = {};
  s.parsed = tmp;
  s.parsed.superblob = nullptr;
  s.parsed.ents = nullptr;
  s.parsed.der = nullptr;
  s.hash = h;
  s.file = now;
  s.path_off = alloc_in_pool(cache, guest_path, path_len);
  if (tmp.ents && tmp.ents_len) {
    s.ents_off = alloc_in_pool(cache, tmp.ents, tmp.ents_len);
    if (!s.ents_off) s.parsed.ents_len = 0;
  }
  if (tmp.der && tmp.der_len) {
    s.der_off = alloc_in_pool(cache, tmp.der, tmp.der_len);
    if (!s.der_off) s.parsed.der_len = 0;
  }
  codesign_parse::free_parsed_sig(&tmp);
  return &s;
}

int copy_token(const void* start, uint32_t length, uint64_t usize, uint64_t uaddr) {
  uint8_t fake[8] = {};
  if (usize < 8) return d::ERANGE_;
  if (!start) return copy_out(uaddr, fake, 8) ? 0 : d::EFAULT_;
  if (usize < length) {
    uint32_t l = __builtin_bswap32(length);
    memcpy(fake + 4, &l, 4);
    if (!copy_out(uaddr, fake, 8)) return d::EFAULT_;
    return d::ERANGE_;
  }
  return copy_out(uaddr, start, length) ? 0 : d::EFAULT_;
}

}

void codesign_before_fork() { g_sig_mu.lock(); }

void codesign_after_fork(bool child) {
  if (!child) {
    g_sig_mu.unlock();
    return;
  }
  new (&g_sig_mu) Lock();
  if (g_state && !g_cache_wipe_on_fork) reset_cache_locked(g_state);
}

bool entitlement(const char* guest_path, const char* key, char* out, size_t cap) {
  out[0] = 0;
  proc::ExecImage img;
  char own[path::kMax];
  const bool self = proc::image_of(proc::self_pid(), own, sizeof own, &img) && strcmp(own, guest_path) == 0;
  Hold lock(g_sig_mu);
  const Sig* s = sig_of(guest_path, self ? &img : nullptr);
  if (!s) return false;
  const uint8_t* ents = sig_ents(g_state, *s);
  if (!ents || s->parsed.ents_len <= 8) return false;
  char want[200];
  int n = snprintf(want, sizeof want, "<key>%s</key>", key);
  const char* p = static_cast<const char*>(memmem(ents + 8, s->parsed.ents_len - 8, want, static_cast<size_t>(n)));
  if (!p) return false;
  const char* end = reinterpret_cast<const char*>(ents) + s->parsed.ents_len;
  p += n;
  auto skip = [&](const char* tag) {
    while (p < end && (*p == ' ' || *p == '\n' || *p == '\t' || *p == '\r')) ++p;
    size_t len = strlen(tag);
    if (static_cast<size_t>(end - p) < len || memcmp(p, tag, len)) return false;
    p += len;
    return true;
  };
  if (skip("<false/>")) return false;
  skip("<array>");
  if (skip("<string>")) {
    const char* e = static_cast<const char*>(memmem(p, static_cast<size_t>(end - p), "</string>", 9));
    size_t len = e ? static_cast<size_t>(e - p) : 0;
    if (len >= cap) len = cap - 1;
    memcpy(out, p, len);
    out[len] = 0;
  } else {
    snprintf(out, cap, "true");
  }
  return true;
}

int entitlement_strings(const char* guest_path, const char* key, char* out, size_t cap) {
  if (cap) out[0] = 0;
  proc::ExecImage img;
  char own[path::kMax];
  const bool self = proc::image_of(proc::self_pid(), own, sizeof own, &img) && strcmp(own, guest_path) == 0;
  Hold lock(g_sig_mu);
  const Sig* s = sig_of(guest_path, self ? &img : nullptr);
  if (!s) return 0;
  const uint8_t* ents = sig_ents(g_state, *s);
  if (!ents || s->parsed.ents_len <= 8) return 0;
  char want[200];
  int n = snprintf(want, sizeof want, "<key>%s</key>", key);
  const char* p = static_cast<const char*>(memmem(ents + 8, s->parsed.ents_len - 8, want, static_cast<size_t>(n)));
  if (!p) return 0;
  const char* end = reinterpret_cast<const char*>(ents) + s->parsed.ents_len;
  p += n;
  auto skip = [&](const char* tag) {
    while (p < end && (*p == ' ' || *p == '\n' || *p == '\t' || *p == '\r')) ++p;
    size_t len = strlen(tag);
    if (static_cast<size_t>(end - p) < len || memcmp(p, tag, len)) return false;
    p += len;
    return true;
  };
  const bool list = skip("<array>");
  int count = 0;
  size_t used = 0;
  while (skip("<string>")) {
    const char* e = static_cast<const char*>(memmem(p, static_cast<size_t>(end - p), "</string>", 9));
    if (!e) break;
    size_t len = static_cast<size_t>(e - p);
    if (used + len + 1 > cap) break;
    memcpy(out + used, p, len);
    out[used + len] = 0;
    used += len + 1;
    ++count;
    p = e + 9;
    if (!list) break;
  }
  return count;
}

bool responsibility_code_info(int32_t pid, ResponsibilityCodeInfo* out) {
  if (!out) return false;
  *out = {};
  char gpath[path::kMax];
  proc::ExecImage img;
  if (!proc::image_of(pid, gpath, sizeof gpath, &img)) return false;

  Hold lock(g_sig_mu);
  const Sig* s = sig_of(gpath, &img);
  const bool sys_path = codesign_parse::is_system_binary_path(gpath);
  if (!s && !sys_path) return false;

  const uint32_t flags = sys_path
                             ? (codesign_parse::kCsBaseFlags | codesign_parse::kCsPlatformBinary)
                             : codesign_parse::status_flags_for(gpath, s->parsed);
  out->csflags = flags;
  out->is_platform = (flags & codesign_parse::kCsPlatformBinary) != 0;

  const char* ident = (s && s->parsed.ident[0]) ? s->parsed.ident : nullptr;
  if (!ident) {
    const char* base = strrchr(gpath, '/');
    ident = (base && base[1]) ? base + 1 : gpath;
  }
  snprintf(out->ident, sizeof out->ident, "%s", ident);

  const char* team = (s && s->parsed.team[0]) ? s->parsed.team : nullptr;
  if (team) snprintf(out->team, sizeof out->team, "%s", team);

  out->platform = (s && s->parsed.macho_platform) ? s->parsed.macho_platform
                                                  : (identity::mac() ? 1u : 2u);
  out->sdk = s ? s->parsed.macho_sdk : 0;

  if (s) {
    const uint8_t* ents = sig_ents(g_state, *s);
    if (ents && s->parsed.ents_len > 8) {
      out->entitlements_xml.assign(ents + 8, ents + s->parsed.ents_len);
    }
  }
  return true;
}

Sys csops(Ctx&, const uint64_t* a, bool with_audit_token) {
  int32_t pid = static_cast<int32_t>(a[0]);
  uint32_t ops = static_cast<uint32_t>(a[1]);
  uint64_t uaddr = a[2], usize = a[3];
  int32_t target_pid = pid ? pid : proc::self_pid();

  if (with_audit_token && a[4] != 0) {
    int32_t tok[8] = {};
    if (!copy_in(tok, a[4], sizeof tok)) return Sys::fail(d::EFAULT_);
    if (tok[5] != target_pid || tok[7] != 1) return Sys::fail(d::ESRCH_);
  }

  char gpath[path::kMax];
  proc::ExecImage img;
  if (!proc::image_of(target_pid, gpath, sizeof gpath, &img)) return Sys::fail(d::ESRCH_);
  switch (ops) {
    case 0: {
      uint32_t flags = codesign_parse::kCsBaseFlags | codesign_parse::kCsPlatformBinary;
      if (!codesign_parse::is_system_binary_path(gpath)) {
        Hold lock(g_sig_mu);
        int open_err = 0;
        const Sig* s = sig_of(gpath, &img, &open_err);
        if (!s) return Sys::fail(d::err(open_err ? open_err : EIO));
        flags = codesign_parse::status_flags_for(gpath, s->parsed);
      }
      if (uaddr == 0 && usize == 0) return Sys::ok();
      if (usize < 4) return Sys::fail(d::ERANGE_);
      if (!copy_out(uaddr, &flags, 4)) return Sys::fail(d::EFAULT_);
      return Sys::ok();
    }
    case 5: {
      if (usize < 20) return Sys::fail(d::ERANGE_);
      uint8_t cdhash[20] = {};
      {
        Hold lock(g_sig_mu);
        int open_err = 0;
        Sig* s = sig_of(gpath, &img, &open_err);
        if (!s && open_err && open_err != ENOENT) return Sys::fail(d::err(open_err));
        if (s && !s->parsed.has_cdhash && s->parsed.cd_pending) {
          SigFd sfd = acquire_sig_fd(gpath, &img, s->file);
          auto res = codesign_parse::ensure_cdhash_status(&s->parsed, sfd.fd);
          if (res == codesign_parse::CdhashResult::kIoError) {
            int e = sfd.fd < 0 ? sfd.err : (errno ? errno : EIO);
            return Sys::fail(d::err(e));
          }
        }
        if (s && s->parsed.has_cdhash) memcpy(cdhash, s->parsed.cdhash, 20);
      }
      if (!copy_out(uaddr, cdhash, 20)) return Sys::fail(d::EFAULT_);
      return Sys::ok();
    }
    case 6: {
      if (usize < 8) return Sys::fail(d::ERANGE_);
      uint64_t off = 0;
      {
        Hold lock(g_sig_mu);
        int open_err = 0;
        const Sig* s = sig_of(gpath, &img, &open_err);
        if (!s && open_err && open_err != ENOENT) return Sys::fail(d::err(open_err));
        if (s) off = s->parsed.slice_offset;
      }
      if (!copy_out(uaddr, &off, 8)) return Sys::fail(d::EFAULT_);
      return Sys::ok();
    }
    case 10: {
      Hold lock(g_sig_mu);
      int open_err = 0;
      const Sig* s = sig_of(gpath, &img, &open_err);
      if (!s) return Sys::fail(d::err(open_err ? open_err : ENOENT));
      if (s->parsed.superblob_len == 0) return Sys::fail(d::ENOENT_);
      if (usize < 8) return Sys::fail(d::ERANGE_);
      if (usize < s->parsed.superblob_len) {
        uint8_t fake[8] = {};
        uint32_t l = __builtin_bswap32(s->parsed.superblob_len);
        memcpy(fake + 4, &l, 4);
        if (!copy_out(uaddr, fake, 8)) return Sys::fail(d::EFAULT_);
        return Sys::fail(d::ERANGE_);
      }
      SigFd sfd = acquire_sig_fd(gpath, &img, s->file);
      uint8_t* blob = nullptr;
      int io_err = 0;
      bool ok = codesign_parse::read_superblob(sfd.fd, s->parsed, &blob, &io_err);
      if (!ok) {
        int e = sfd.fd < 0 ? sfd.err : (io_err ? io_err : EIO);
        return Sys::fail(d::err(e));
      }
      int e = copy_token(blob, s->parsed.superblob_len, usize, uaddr);
      free(blob);
      return e ? Sys::fail(e) : Sys::ok();
    }
    case 7: case 16: {
      Hold lock(g_sig_mu);
      int open_err = 0;
      const Sig* s = sig_of(gpath, &img, &open_err);
      if (!s) {
        if (open_err && open_err != ENOENT) return Sys::fail(d::err(open_err));
        int e = copy_token(nullptr, 0, usize, uaddr);
        return e ? Sys::fail(e) : Sys::ok();
      }
      int e = ops == 7 ? copy_token(sig_ents(g_state, *s), s->parsed.ents_len, usize, uaddr)
                       : copy_token(sig_der(g_state, *s), s->parsed.der_len, usize, uaddr);
      return e ? Sys::fail(e) : Sys::ok();
    }
    case 11: case 14: {
      Hold lock(g_sig_mu);
      int open_err = 0;
      const Sig* s = sig_of(gpath, &img, &open_err);
      if (!s) return Sys::fail(d::err(open_err ? open_err : ENOENT));
      const char* id = ops == 11 ? s->parsed.ident : s->parsed.team;
      if (!id[0]) return Sys::fail(d::ENOENT_);
      if (usize < 8) return Sys::fail(d::ERANGE_);
      uint32_t idlen = static_cast<uint32_t>(strlen(id)) + 1, len = idlen + 8;
      uint8_t fake[8] = {};
      uint32_t l = __builtin_bswap32(len);
      memcpy(fake + 4, &l, 4);
      if (!copy_out(uaddr, fake, 8)) return Sys::fail(d::EFAULT_);
      if (usize < len) return Sys::fail(d::ERANGE_);
      if (!copy_out(uaddr + 8, id, idlen)) return Sys::fail(d::EFAULT_);
      return Sys::ok();
    }
    case 17: {
      uint32_t cat = codesign_parse::kValidationCategoryPlatform;
      if (!codesign_parse::is_system_binary_path(gpath)) {
        Hold lock(g_sig_mu);
        int open_err = 0;
        const Sig* s = sig_of(gpath, &img, &open_err);
        if (!s) return Sys::fail(d::err(open_err ? open_err : EIO));
        cat = codesign_parse::validation_category_for(gpath, s->parsed);
      }
      if (uaddr == 0 && usize == 0) return Sys::ok();
      if (usize < 4) return Sys::fail(d::ERANGE_);
      if (!copy_out(uaddr, &cat, 4)) return Sys::fail(d::EFAULT_);
      return Sys::ok();
    }
    case 1: case 2: case 3: case 8: case 9: case 12: case 13: case 15:
      return Sys::ok();
    default:
      ILOG(kMissing, "csops op %u", ops);
      return Sys::fail(d::EINVAL_);
  }
}

}
