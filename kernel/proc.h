// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstddef>
#include <cstdint>

#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <vector>

#include "cred.h"
#include "path.h"
#include "trap.h"

struct rusage;

namespace idroid::proc {

void init_first(int32_t pid);
int32_t self_pid();

int clone_helper(int (*fn)(void*), void* stack, int flags, void* arg);
int wait_helper(int pid, int* status, bool nohang = false);

void* shared_slot(const char* name, size_t size);
inline constexpr unsigned kMaxPtys = 1024;
void set_pty_owner(unsigned n, uint32_t uid);
void set_pty_ids(unsigned n, uint32_t uid, uint32_t gid);
bool set_pty_mode(unsigned n, uint32_t mode);
void forget_pty_owner(unsigned n);
void pty_ids(unsigned n, uint32_t* uid_out, uint32_t* gid_out);
uint32_t pty_owner(unsigned n);
uint32_t pty_gid(unsigned n);
bool pty_mode(unsigned n, uint16_t* out);

std::atomic<uint32_t>* events_word();
struct ExitWatch;
void unwatch_exit(ExitWatch* watch);
bool event_state(int32_t pid, uint32_t* execs, uint32_t* forks, bool* exited, int32_t* status,
                 ExitWatch** watch = nullptr);
bool watch_proc(int32_t pid, uint32_t* execs, uint32_t* forks, bool* exited, int32_t* status,
                ExitWatch** watch);
void unwatch_proc(int32_t pid);
struct EventState {
  int32_t pid;
  ExitWatch* watch;
  uint32_t execs, forks;
  int32_t status;
  bool found, exited;
};
void event_states(EventState* st, int n);

void post_signal(int32_t pid, int dsig);
void signal_self(int dsig);
uint32_t signal_posts(int32_t pid, int dsig);
void signal_posts_all(int32_t pid, uint32_t (&out)[32]);
void set_signal_watched(bool on);
uint32_t watch_signal(int32_t dsig);

void record_exec_image(const char* guest_path, char* canonical_out, size_t canonical_cap,
                       int argc = 0, const char* const* argv = nullptr, bool own_responsibility = false);

int read_spawn_attr(uint64_t attr, uint64_t attr_size, uint8_t out[16], uint32_t& proc_type,
                    uint16_t* jetsam_flags = nullptr, int32_t* jetsam_priority = nullptr);

int read_spawn_posix_cred(uint64_t addr, uint64_t size, bool privileged,
                          idroid::cred::SpawnPosixCred* out, bool* present);

int resolve_spawn_path(const char* gpath, uint64_t fa, uint64_t fa_size,
                       char* host_out, char* canonical_out,
                       std::vector<uint8_t>* actions_out = nullptr,
                       char* base_out = nullptr);

[[noreturn]] void exec_image(const char* path, const char* invoked_path, const char* const* argv,
                             const char* const* envp);

void on_exit(int status);
void leave(int32_t pid);
void wait_for_leaving();
void note_tweak_culprit(const char* dylib_name, bool from_backtrace);

bool ending();
void stay_if_ending();

trap::Sys posix_spawn(trap::Ctx& c, const uint64_t* a);
bool spawned_as_app();
bool is_ui_shell(const char* path);
bool interactive_main_thread();
bool frame_thread_sent();
bool should_send_frame_thread();
trap::Sys execve(trap::Ctx& c, const uint64_t* a);
[[noreturn]] void exec_replace(const char* path, const char* const* argv);
trap::Sys fork();
trap::Sys wait4(trap::Ctx& c, const uint64_t* a);
trap::Sys wait_id(trap::Ctx& c, const uint64_t* a);
trap::Sys kill(trap::Ctx& c, const uint64_t* a);
bool may_signal(int32_t pid, int dsig);
int terminate_process(int32_t pid);
struct DirtyState {
  enum Flavor : int { kTrack = 1, kSet = 2, kGet = 3, kClear = 4 };
  static constexpr uint32_t kTracked = 1, kIdleExit = 2, kDefer = 4, kLaunching = 8, kDeferAlways = 0x10;
  static constexpr uint32_t kIsDirty = 4, kIsLaunching = 8;
  static constexpr int64_t kIdleAfterNs = 10000000000LL;

  uint32_t flags;
  bool by_self;
  bool by_other;
  int64_t clean_at_ns;
  int64_t tracked_at_ns;

  bool dirty() const { return by_self || by_other; }
  bool busy(int64_t now_ns) const {
    return (flags & kTracked) && (dirty() || now_ns - clean_at_ns < kIdleAfterNs);
  }
  int track(uint32_t want, int64_t now_ns);
  int set(bool self, bool on, int64_t now_ns);
  int clear(uint32_t what);
  uint32_t get() const;
};
trap::Sys dirty_control(int32_t pid, int flavor, uint32_t arg);
struct MemoryStatus {
  static constexpr int32_t kPrioIdleHead = -2;
  static constexpr int32_t kPrioDefaultAlias = -1;
  static constexpr int32_t kPrioIdle = 0;
  static constexpr int32_t kPrioAgingBand2 = 20;
  static constexpr int32_t kPrioBackground = 30;
  static constexpr int32_t kPrioElevatedInactive = 40;
  static constexpr int32_t kPrioDriverApple = 150;
  static constexpr int32_t kPrioDefault = 180;
  static constexpr int32_t kPrioMax = 210;

  static constexpr uint8_t kRelaunchUnknown = 0;
  static constexpr uint8_t kRelaunchLow = 1;
  static constexpr uint8_t kRelaunchMed = 2;
  static constexpr uint8_t kRelaunchHigh = 4;

  static constexpr uint32_t kManaged = 1u << 0;
  static constexpr uint32_t kPriorityUpdated = 1u << 1;
  static constexpr uint32_t kPriorityAssertion = 1u << 2;
  static constexpr uint32_t kElevatedInactive = 1u << 3;
  static constexpr uint32_t kEffectiveInit = 1u << 4;
  static constexpr uint32_t kMemlimitSet = 1u << 5;

  static constexpr uint16_t kSpawnJetsamSet = 0x8000;
  static constexpr uint16_t kSpawnJetsamUseEffective = 0x0001;
  static constexpr uint16_t kSpawnRelaunchMask = 0x0030;
  static constexpr uint16_t kSpawnRelaunchLow = 0x0010;
  static constexpr uint16_t kSpawnRelaunchMed = 0x0020;
  static constexpr uint16_t kSpawnRelaunchHigh = 0x0030;

  static constexpr uint32_t kCmdGetPriorityList = 1;
  static constexpr uint32_t kCmdSetPriorityProperties = 2;
  static constexpr uint32_t kCmdGetJetsamSnapshot = 3;
  static constexpr uint32_t kCmdSetMemlimitProperties = 7;
  static constexpr uint32_t kCmdGetMemlimitProperties = 8;
  static constexpr uint32_t kMemlimitFatal = 1;
  static constexpr uint32_t kCmdElevatedInactiveEnable = 14;
  static constexpr uint32_t kCmdElevatedInactiveDisable = 15;
  static constexpr uint32_t kCmdSetProcessIsManaged = 16;
  static constexpr uint32_t kCmdGetProcessIsManaged = 17;
  static constexpr uint32_t kCmdGrpSetProperties = 100;
  static constexpr uint32_t kFlagSetPriorityAssertion = 0x1;
  static constexpr uint32_t kFlagGrpSetPriority = 0x8;

  int32_t requested_priority;
  int32_t effective_priority;
  int32_t assertion_priority;
  int32_t memlimit_active;
  int32_t memlimit_inactive;
  int64_t idle_since_ns;
  uint64_t user_data;
  uint32_t state;
  uint8_t relaunch_flags;
  bool memlimit_active_fatal;
  bool memlimit_inactive_fatal;

  bool managed() const { return (state & kManaged) != 0; }
  bool has_assertion() const {
    return (state & kPriorityAssertion) != 0 && assertion_priority > kPrioIdle;
  }
  bool elevated_inactive() const { return (state & kElevatedInactive) != 0; }
  int32_t effective_requested_priority() const {
    return (state & kPriorityUpdated) ? requested_priority : kPrioDefault;
  }
  int32_t current_effective_priority() const {
    return (state & kEffectiveInit) ? effective_priority : kPrioDefault;
  }
  bool in_idle_band() const {
    return !(state & kEffectiveInit) || effective_priority == kPrioIdle;
  }
  bool relaunch_reapable() const {
    return relaunch_flags == kRelaunchUnknown || relaunch_flags == kRelaunchLow;
  }

  static bool normalize_priority(int32_t in, int32_t& out);
  void apply_effective(int32_t target, const DirtyState& dirty, int64_t now_ns,
                       bool allow_elevated = true);
  int set_priority(int32_t priority, uint64_t data, bool is_assertion, const DirtyState& dirty,
                   int64_t now_ns, bool is_effective = false);
  void on_dirty_transition(const DirtyState& dirty, int64_t now_ns);
  void set_managed(bool on);
  void set_elevated_inactive(bool on, bool effective_now, const DirtyState& dirty, int64_t now_ns);
  void apply_spawn(uint16_t jetsam_flags, int32_t priority, uint32_t proc_type,
                   const DirtyState& dirty, int64_t now_ns);
};
trap::Sys memorystatus_control(uint32_t cmd, int32_t pid, uint32_t flags, uint64_t buffer,
                               uint64_t buffersize);
trap::Sys getppid();
int32_t responsible_of(int32_t pid);
bool set_responsible(int32_t pid, int32_t responsible);
bool path_of(int32_t pid, char* out, size_t cap);
bool exec_of(int32_t pid, char* path, size_t path_cap, uint32_t* argc, char* out, size_t cap,
             size_t* len);
struct ExecImage {
  uint8_t uuid[16];
  uint64_t min_address;
  uint64_t dev, ino, size;
  int64_t mtime_ns;
  int32_t host_pid;
  int32_t fd;
};
bool image_of(int32_t pid, char* path, size_t cap, ExecImage* out);
bool is_image_fd(int fd);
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
struct MemoryPressure {
  int16_t level;
  bool incomplete;

  MemoryPressure sample(long total_kb, long avail_kb) const {
    if (total_kb <= 0 || avail_kb < 0 || avail_kb > total_kb) return {level, true};
    return {static_cast<int16_t>(static_cast<__int128>(avail_kb) * 100 / total_kb), false};
  }
};
MemoryPressure memory_pressure();
inline int32_t memorystatus_level() { return memory_pressure().level; }
bool host_mem_available_bytes(uint64_t* out);
bool is_protected_daemon(const char* path);
bool is_early_shed_appex(const char* path);
struct ShedLevels {
  long ondemand_pct;
  long interactive_pct;
  long severe_pct;
  long critical_pct;
};
ShedLevels shed_levels(long total_kb);
int oom_score_adj(const char* path, bool suspended);
int shed_tier(const char* path, long pct, const ShedLevels& levels, bool busy = false);
int oom_score_adj(const char* path, bool suspended);
int shed_budget(long total_kb, long avail_kb, long swap_total_kb, long swap_free_kb,
                int early_appex);
struct SwapPressurePolicy {
  int keep_suspended_apps = -1;
  int keep_suspended_helpers = -1;
  int64_t min_suspended_ns = 0;
  bool expedite_idle_exit = false;
  bool shed_idle_daemons = false;
  int early_appex_limit = 16;
  int swap_budget = 0;
  bool elevated_pressure = false;
};
SwapPressurePolicy swap_pressure_policy(long total_kb, long avail_kb, long swap_total_kb,
                                        long swap_free_kb, int64_t hidden_for_ns, bool is_mac,
                                        int live_procs = 0);
bool is_sheddable_suspended_app(const char* path, bool held, int64_t held_since_ns,
                                int64_t now_ns, int64_t min_suspended_ns);
bool is_sheddable_suspended_helper_app(const char* path, bool held, int64_t held_since_ns,
                                       int64_t now_ns, int64_t min_suspended_ns);
bool is_early_shed_idle_daemon(const char* path, const DirtyState& dirty, int64_t now_ns,
                               const MemoryStatus& memstat = {});
inline constexpr long kLowRamTotalKb = 13L * 512 * 1024;
struct IdleExitPolicy {
  int64_t min_idle_ns = 0;
  int budget = 0;
};
IdleExitPolicy idle_exit_policy(int64_t uptime_ns, int64_t hidden_for_ns, int live_procs,
                                bool is_mac, long total_kb = 0);
int effective_idle_exit_budget(const IdleExitPolicy& iep, const SwapPressurePolicy& sp);
bool is_reapable_idle_exit(const char* path, const DirtyState& dirty, const MemoryStatus& memstat,
                           int64_t now_ns, int64_t min_idle_ns, bool allow_early_appex = true);
bool is_reapable_idle_managed_appex(const char* path, const DirtyState& dirty,
                                    const MemoryStatus& memstat, bool held, int64_t held_since_ns,
                                    int64_t now_ns, int64_t min_idle_ns);
class IdleExitHistory {
 public:
  static constexpr int64_t kFastRespawnNs = 300000000000LL;
  bool may_reap(const char* path, int64_t back_ns);
  void reaped(const char* path, int64_t now_ns);

 private:
  static constexpr int kCap = 256;
  struct Entry {
    uint64_t hash;
    int64_t last_reap_ns;
    bool pinned;
  };
  static uint64_t hash(const char* path);
  Entry entries_[kCap] = {};
};
void set_panel_visible(bool visible);
void notify_panel_resume(pid_t skip_host_pid = 0);
bool is_resume_warm_shell(const char* path);
bool should_run_shell_resume_warm(uint32_t seen_gen, uint32_t cur_gen, bool hidden,
                                  pid_t skip_host_pid, pid_t self_host_pid);
class ShedHistory {
 public:
  static constexpr int64_t kBaseNs = 20000000000LL;
  static constexpr int kMaxDoublings = 5;
  static constexpr int64_t wait_ns(int again) {
    return kBaseNs << (again < 0 ? 0 : again > kMaxDoublings ? kMaxDoublings : again);
  }
  bool may_shed(const char* path, int64_t now_ns, bool severe) const;
  void shed(const char* path, int64_t now_ns);

 private:
  static constexpr int kCap = 512;
  struct Entry {
    uint64_t hash;
    int64_t at_ns;
    int again;
  };
  static uint64_t hash(const char* path);
  Entry entries_[kCap] = {};
};
int host_pids(int32_t* out, int cap);
inline constexpr int kMaxProcs = 512;
int guest_pids(int32_t (&out)[kMaxProcs]);
int filter_pids(int type, uint32_t arg, int32_t (&out)[kMaxProcs]);

struct Memory {
  uint64_t size, resident, peak, anon, file, swap, locked, csw;
  uint64_t footprint() const { return anon + swap; }
};
uint64_t guest_vsize(int host_pid);
bool memory(int host_pid, Memory& out, bool want_vsize = false);
struct DiskIO {
  uint64_t read, written;
};
DiskIO disk_io(int host_pid);

void set_cwd(const char* guest_cwd);
bool cwd_of(int32_t pid, char* out, size_t cap);
void set_root();
void sync_root();
bool root_of(int32_t pid, char* out, size_t cap);

bool coalition_of_pid(int32_t pid, uint64_t (&ids)[2]);
struct CoalitionEntry {
  uint64_t id;
  uint32_t type;
  uint32_t tasks;
};
int list_coalitions(int type, bool own_only, uint32_t euid, CoalitionEntry* out, int max_out);
int coalition_pids(uint64_t cid, bool own_only, uint32_t euid, int32_t* out, int max_out, bool* exists_any = nullptr);

enum : uint32_t {
  kCoalitionResource = 0,
  kCoalitionJetsam = 1,
  kCoalitionPolicySuppress = 1,
  kCoalitionPolicySuppressNone = 0,
  kCoalitionPolicySuppressDarwinBg = 1,
};
int coalition_type_of(uint64_t cid);
int coalition_policy_set(uint64_t cid, uint32_t flavor, uint32_t value);

struct Transfers {
  std::atomic<uint64_t> reads, writes, read_bytes, written_bytes;
  std::atomic<uint64_t> received, sent, packets_in, packets_out;
  std::atomic<uint64_t> lo_received, lo_sent, lo_packets_in, lo_packets_out;
};
Transfers& transfers();

void record_net(bool tcp, bool send, bool loopback, uint64_t bytes, uint64_t packets);

struct NetSnapshot {
  int32_t pid;
  uint32_t uid;
  char comm[17];
  uint64_t tcp_rx_bytes, tcp_tx_bytes, tcp_rx_packets, tcp_tx_packets;
  uint64_t udp_rx_bytes, udp_tx_bytes, udp_rx_packets, udp_tx_packets;
};
int snapshot_net(NetSnapshot* out, int max_out);
uint64_t start_abstime_of(int32_t pid);
bool start_time_of(int32_t pid, int64_t* sec, int32_t* usec);

struct Cred {
  uint32_t ruid, euid, svuid, rgid, egid, svgid;
  bool sugid = false;
  uint32_t ngroups = 0;
  uint32_t groups[16] = {};
  uint32_t groups_seq = 0;
};
inline uint32_t group_list(const Cred& cr, uint32_t out[16]) {
  for (;;) {
    const uint32_t seq = __atomic_load_n(&cr.groups_seq, __ATOMIC_ACQUIRE);
    if (seq & 1) continue;
    uint32_t stored[16];
    uint32_t n = __atomic_load_n(&cr.ngroups, __ATOMIC_RELAXED);
    if (n > 16) n = 16;
    for (uint32_t i = 0; i < n; ++i) stored[i] = __atomic_load_n(&cr.groups[i], __ATOMIC_RELAXED);
    const uint32_t egid = __atomic_load_n(&cr.egid, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (__atomic_load_n(&cr.groups_seq, __ATOMIC_RELAXED) != seq) continue;
    out[0] = egid;
    uint32_t k = 1;
    for (uint32_t i = 0; i < n && k < 16; ++i) {
      bool seen = false;
      for (uint32_t j = 0; j < k; ++j) seen |= out[j] == stored[i];
      if (!seen) out[k++] = stored[i];
    }
    return k;
  }
}
inline bool in_group(const Cred& cr, uint32_t gid, uint32_t primary) {
  if (gid == primary) return true;
  uint32_t list[16];
  const uint32_t n = group_list(cr, list);
  for (uint32_t i = 1; i < n; ++i)
    if (list[i] == gid) return true;
  return false;
}
inline int granted_access(const Cred& cr, uint32_t uid, uint32_t gid, const struct stat& st) {
  if (uid == 0) return R_OK | W_OK | (S_ISREG(st.st_mode) && !(st.st_mode & 0111) ? 0 : X_OK);
  const int shift = st.st_uid == uid ? 6 : in_group(cr, st.st_gid, gid) ? 3 : 0;
  return (st.st_mode >> shift) & 7;
}
Cred& cred();
int set_groups(const uint32_t* gids, uint32_t n);
void adopt_posix_cred(Cred& cr, const idroid::cred::SpawnPosixCred& info);
bool set_ids(bool gid, idroid::cred::Which which, uint32_t a, uint32_t b, Cred* result);
inline constexpr uint32_t kAuthIdNone = UINT32_MAX - 100;
int assume_identity(uint32_t uid, uint32_t gid);
bool assumed_identity();
extern const char* g_guest_env[16];
extern bool g_guest_env_all[16];
extern int g_nguest_env;
extern const char* g_p_core_programs;
extern const char* g_e_core_programs;
extern bool g_packages_enabled;
extern bool g_tweaks_enabled;
bool safe_mode_active();
void write_safe_mode_marker(const char* culprit, bool exact, uint32_t crashes);
extern const char* g_panel_env;
inline constexpr uint32_t kNoPersona = 0xffffffffu;
inline constexpr uint32_t kSystemPersona = 99;
uint32_t persona_of_pid(int32_t pid);
uint32_t self_persona();
int32_t asid();
void set_asid(int32_t id);
int32_t asid_of_pid(int32_t pid);
bool audit_session_in_use(int32_t asid);
void set_sandboxed();
bool sandboxed(int32_t pid);
void set_sandbox_bypass(bool bypass);
bool sandbox_bypass_of_pid(int32_t pid);
bool tweak_injected(int32_t pid);
void load_tweak_daemons();
bool set_container(int32_t pid, const char* path);
bool container_of_pid(int32_t pid, char* out, size_t cap);
bool self_container(char* out, size_t cap);
bool has_container();
bool container_expected();
bool is_bootstrap_tool(const char* path);
bool update_dyld_info(uint64_t addr, uint64_t size);
bool dyld_info_of_pid(int32_t pid, uint64_t* addr, uint64_t* size);
void issue_container(int32_t pid, const char* path);
bool consume_container(const char* path);
bool cred_of_pid(int32_t pid, Cred* out);
struct ResponsibleProcess {
  int32_t pid, asid;
  Cred cred;
  char path[path::kMax];
};
bool responsible_process_of(int32_t pid, ResponsibleProcess* out);
struct PeerIdentity {
  int32_t pid;
  Cred cred;
  bool exited;
};
bool peer_identity_of_host_pid(int32_t host_pid, PeerIdentity* out);
void children_usage(struct rusage* out);
struct Info {
  int32_t pid;
  char comm[17];
  int32_t ppid;
  int32_t pgid;
  Cred cred;
  bool exited;
};
bool info_of_pid(int32_t pid, Info* out);
int procs_matching(int type, uint32_t arg, Info* out, int cap);
trap::Sys set_darwin_role(int32_t pid, int32_t darwin_role);
trap::Sys get_darwin_role(int32_t pid);
bool task_role_of_pid(int32_t pid, int32_t* role);
bool set_task_role_of_pid(int32_t pid, int32_t role);
struct TaskSuppressionPolicy {
  int32_t active;
  int32_t lowpri_cpu;
  int32_t timer_throttle;
  int32_t disk_throttle;
  int32_t throughput_qos;
  int32_t suppressed_cpu;
  int32_t background_sockets;
};
bool task_suppression_of_pid(int32_t pid, TaskSuppressionPolicy* out);
bool set_task_suppression_of_pid(int32_t pid, const TaskSuppressionPolicy& policy);
trap::Sys suspend_resume(int32_t pid, bool suspend);
trap::Sys pid_suspend_resume(int32_t pid, bool suspend);
int task_suspend_resume(int task, bool suspend);

int darwin_signal_to_linux(int sig);
int linux_signal_to_darwin(int sig);

}
