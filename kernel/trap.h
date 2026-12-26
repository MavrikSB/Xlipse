// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstddef>
#include <cstdint>
#include <ucontext.h>

#include "fsevents.h"

namespace idroid {
struct ThreadHost;
}

namespace idroid::trap {

struct Ctx {
  ucontext_t* uc;
  ThreadHost* th;
  uint64_t* x() { return reinterpret_cast<uint64_t*>(uc->uc_mcontext.regs); }
};

struct Sys {
  int err = 0;
  uint64_t v0 = 0, v1 = 0;
  static Sys ok(uint64_t v = 0, uint64_t v1 = 0) { return {0, v, v1}; }
  static Sys fail(int e) { return {e, 0, 0}; }
};

void dispatch(ucontext_t* uc);
[[noreturn]] void guest_crashed(int sig);

bool copy_in(void* dst, uint64_t src, size_t n);
bool copy_out(uint64_t dst, const void* src, size_t n);

Sys bsd(Ctx& c, int num, const uint64_t* a);
void task_counters(int host_pid, uint8_t (&task)[96], bool want_vsize = true);
uint64_t mach(Ctx& c, int num, const uint64_t* a);

void reset_sync_after_fork();
bool synthetic_device(const char* host_path);
bool is_anonymous_pipe(int fd);
int guest_pipe2(int* fds, int flags);
void close_exec_pipes();

uint32_t net_ipv4_source();
bool net_en0_ipv4(uint32_t* addr, uint32_t* mask);
void necp_route_event();
bool necp_has_route_watch();
void necp_route_tick();
void necp_duplicated(int from, int to, bool clofork = false, bool fileport = false);
int necp_clofork(int fd, int flags = -1);
void net_fd_closed(int fd);
bool net_is_internal_fd(int fd);
bool icmp_poll_err_is_readable(int fd);
ssize_t icmp_format_errqueue_packet(int fd, uint8_t ee_type, uint8_t ee_code, uint32_t offender_ip,
                                    uint32_t orig_dst_ip, const uint8_t* err_payload,
                                    size_t err_payload_len, bool peek, uint8_t* dst_buf,
                                    size_t dst_cap, bool* truncated_out = nullptr);
uint32_t net_guest_ifindex_to_host(uint32_t gif);
uint32_t net_host_ifindex_to_guest(uint32_t hif);
void necp_before_fork();
void necp_after_fork();
enum class NecpReset { Fork, Spawn, Exec };
void necp_reset(NecpReset how);

bool entitlement(const char* guest_path, const char* key, char* out, size_t cap);
int entitlement_strings(const char* guest_path, const char* key, char* out, size_t cap);
void codesign_before_fork();
void codesign_after_fork(bool child);

void init_status_lock();
int spawn_open(const char* name, int flags, unsigned mode);
Sys checked_truncate(const char* name, int64_t length);
bool is_open_receiver(int fd);
bool begin_open_exec();
void end_open_exec();
void open_before_fork();
void open_after_fork(bool child);

void reset_fd_slots_after_fork();
int close_guest_slot(int fd);
int replace_guest_slot(int from, int to, int flags);

void init_ino_cache();
bool set_casefold_volume(const char* guest);
void init_boot_session();
void record_inode_path(int32_t fsid, uint64_t ino, const char* guest_path, bool listed = false);
void note_inode_path(int32_t fsid, uint64_t ino, const char* guest_path);
bool lookup_inode_path(int32_t fsid, uint64_t ino, char* out, size_t cap);
bool lookup_local_inode_path(int32_t fsid, uint64_t ino, char* out, size_t cap);
bool find_inode_path(int32_t fsid, uint64_t ino, char* out, size_t cap,
                     const char* stale = nullptr);

int add_volume(const char* on, const char* from, const char* name, uint32_t flags, const char* image,
               uint64_t image_dev, uint64_t image_ino, uint64_t size, uint64_t free, bool pending = false,
               const char* token = nullptr);
bool publish_volume(int32_t fsid);
bool cancel_volume(int32_t fsid);
struct AttachedVolume {
  char on[256], image[1024];
  int32_t fsid;
  uint64_t size;
};
int list_volumes(AttachedVolume* out, int cap);
bool remove_volume(const char* on);
void hidden_folder_made();
void hidden_folder_gone();

class VolumePlaces {
 public:
  explicit VolumePlaces(const char* host_path);
  VolumePlaces(const char* a, const char* b);
  VolumePlaces();
  ~VolumePlaces();
  VolumePlaces(const VolumePlaces&) = delete;
  VolumePlaces& operator=(const VolumePlaces&) = delete;

 private:
  bool held_ = false;
};

bool under_volumes(const char* host_path);

int pin_volume_path(const char* host_path, char* out, size_t cap, int* err);
bool volume_of_image(uint64_t image_dev, uint64_t image_ino, char* on, size_t cap);
class VolumeAccess {
 public:
  enum class Kind { Open, Eject };
  explicit VolumeAccess(const char* host_path, Kind kind = Kind::Open);
  ~VolumeAccess();
  explicit operator bool() const { return allowed_; }
  VolumeAccess(const VolumeAccess&) = delete;
  VolumeAccess& operator=(const VolumeAccess&) = delete;

 private:
  int volume_ = -1, slot_ = -1;
  uint64_t generation_ = 0;
  bool allowed_ = true;
};

bool is_volume(const char* on);
bool volumes_attached();
bool read_only_folders();
bool on_attached_volume(const char* host_path);

int32_t volume_dev(const char* host_path, bool* at_root = nullptr);
bool identity_matches(int32_t fsid, const char* host_path);
int32_t firmlink_alias(int32_t fsid);
int32_t volume_dev(int fd);
Sys quarantine_file(uint32_t call, uint64_t arg);
Sys unlink_file(const char* name);
Sys rename_files(const char* from, const char* to, unsigned flags);
bool volume_root(const char* guest);
const char* firmlink_mount(const char* guest);

struct EventFile {
  int32_t type;
  bool known = false;
  fsevents::File file;
  EventFile(int32_t event, const char* host);
  void post(const EventFile* to = nullptr) const;
};
void event_created(const char* host);

int32_t audit_auid_of(int32_t asid);

struct AuditIdentity { int32_t asid, auid; };
AuditIdentity audit_identity_of_pid(int32_t pid);

int fchmod_extended(int fd, uint32_t uid, uint32_t gid, int32_t mode);

Sys named_sem_open(const char* name, int oflag, uint32_t value);
Sys named_sem_unlink(const char* name);

bool apfs_fsctl(int fd, uint64_t path_addr, uint32_t req, uint64_t data, uint64_t options, Sys* out);
Sys getattrlist_path(const char* guest_path, uint64_t alist, uint64_t buf, size_t size, uint64_t options);
Sys fsetattrlist_fd(int fd, uint64_t alist, uint64_t buf, size_t size, uint64_t options);

const char* bsd_name(int num);
const char* mach_name(int num);

}
