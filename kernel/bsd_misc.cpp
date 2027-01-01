// SPDX-License-Identifier: GPL-3.0-or-later

#include <unistd.h>
#include <cerrno>
#include <cstdio>
#include <sys/syscall.h>
#include <fcntl.h>

#include <atomic>
#include <cstring>
#include <ctime>
#include <vector>

#include "commpage.h"
#include "darwin.h"
#include "device_id.h"
#include "fileport.h"
#include "fsevents.h"
#include "identity.h"
#include "ipc.h"
#include "kevent.h"
#include "loader.h"
#include "log.h"
#include "path.h"
#include "persona.h"
#include "mig.h"
#include "proc.h"
#include "shm.h"
#include "signals.h"
#include "system_event.h"
#include "torch.h"
#include "trap.h"
#include "vm.h"
#include "gen/trap_names.inc"

namespace idroid { extern char g_exe_path[1024]; }

namespace idroid::trap {
namespace {

using namespace idroid::gen;
namespace d = idroid::darwin;

bool zero_guest(uint64_t dst, size_t n) {
  if (!n) return true;
  if (!vm::range_in_guest(dst, n)) return false;
  static constexpr uint8_t kZeros[256] = {};
  while (n > 0) {
    size_t chunk = n < sizeof kZeros ? n : sizeof kZeros;
    if (!copy_out(dst, kZeros, chunk)) return false;
    dst += chunk;
    n -= chunk;
  }
  return true;
}

std::atomic<uint64_t> g_next_coalition{100};

struct PersonaTable {
  shm::Lock lock;
  uint32_t next_id;
  int n;
  uint8_t info[64][348];
};
PersonaTable* g_personas;
using proc::kSystemPersona;

struct AuditSession {
  bool used;
  int32_t asid;
  int32_t auid;
  uint32_t mask_s, mask_f;
  uint8_t termid[24];
  uint64_t flags;
};
struct AuditTable {
  static constexpr int kCapacity = 512;
  shm::Lock changes;
  shm::Lock lock;
  int32_t next_asid;
  AuditSession sessions[kCapacity];
};
static_assert(sizeof(AuditTable) <= 32 * 1024);
std::atomic<AuditTable*> g_audit;

AuditTable* audit_table() {
  if (auto* t = g_audit.load(std::memory_order_acquire)) return t;
  auto* t = static_cast<AuditTable*>(proc::shared_slot("audit", sizeof(AuditTable)));
  {
    shm::Hold h(t->lock);
    if (t->next_asid == 0) {
      t->next_asid = 100001;
      auto& s = t->sessions[0];
      s.used = true;
      s.asid = 100000;
      s.auid = -1;
      s.flags = 0x1;
    }
  }
  g_audit.store(t, std::memory_order_release);
  return t;
}

AuditSession* audit_find_locked(AuditTable* t, int32_t asid) {
  for (auto& s : t->sessions)
    if (s.used && s.asid == asid) return &s;
  return nullptr;
}

AuditSession* audit_alloc_locked(AuditTable* t, int32_t asid) {
  if (auto* s = audit_find_locked(t, asid)) return s;
  for (auto& s : t->sessions) {
    if (!s.used) {
      memset(&s, 0, sizeof s);
      s.used = true;
      s.asid = asid;
      s.auid = -1;
      return &s;
    }
  }
  return nullptr;
}

void audit_make_room(AuditTable* t, int32_t requested) {
  std::vector<int32_t> ids;
  ids.reserve(AuditTable::kCapacity);
  {
    shm::Hold h(t->lock);
    for (const auto& s : t->sessions) {
      if (!s.used || s.asid == requested) return;
      if (s.asid != 100000) ids.push_back(s.asid);
    }
  }
  for (int32_t id : ids) {
    if (proc::audit_session_in_use(id)) continue;
    shm::Hold h(t->lock);
    if (auto* s = audit_find_locked(t, id)) s->used = false;
    return;
  }
}

bool copy_out_audit_addr(const AuditSession& s, uint64_t dst, size_t len) {
  if (!vm::range_in_guest(dst, len)) return false;
  uint8_t buf[48] = {};
  memcpy(buf + 0, &s.auid, 4);
  memcpy(buf + 4, &s.mask_s, 4);
  memcpy(buf + 8, &s.mask_f, 4);
  memcpy(buf + 12, s.termid, 24);
  memcpy(buf + 36, &s.asid, 4);
  memcpy(buf + 40, &s.flags, 8);
  size_t head = len < sizeof buf ? len : sizeof buf;
  if (head && !copy_out(dst, buf, head)) return false;
  if (len > sizeof buf && !zero_guest(dst + sizeof buf, len - sizeof buf)) return false;
  return true;
}

bool copy_out_audit_pinfo_addr(const AuditSession& s, uint64_t dst, size_t len) {
  if (!vm::range_in_guest(dst, len)) return false;
  uint8_t buf[52] = {};
  memcpy(buf + 0, &s.auid, 4);
  memcpy(buf + 4, &s.mask_s, 4);
  memcpy(buf + 8, &s.mask_f, 4);
  memcpy(buf + 12, s.termid, 24);
  memcpy(buf + 36, &s.asid, 4);
  memcpy(buf + 44, &s.flags, 8);
  size_t head = len < sizeof buf ? len : sizeof buf;
  if (head && !copy_out(dst, buf, head)) return false;
  if (len > sizeof buf && !zero_guest(dst + sizeof buf, len - sizeof buf)) return false;
  return true;
}

void persona_fill(uint8_t* info, uint32_t id, int32_t type, uint32_t uid, const char* name) {
  memset(info, 0, 348);
  uint32_t v = 2;
  memcpy(info, &v, 4);
  memcpy(info + 4, &id, 4);
  memcpy(info + 8, &type, 4);
  memcpy(info + 12, &uid, 4);
  memcpy(info + 84, &uid, 4);
  snprintf(reinterpret_cast<char*>(info + 88), 256, "%s", name);
  memcpy(info + 344, &uid, 4);
}

PersonaTable* personas() {
  if (!g_personas) {
    g_personas = static_cast<PersonaTable*>(proc::shared_slot("personas", sizeof(PersonaTable)));
    shm::Hold h(g_personas->lock);
    if (g_personas->n == 0 && !identity::tv()) {
      int& n = g_personas->n;
      if (!identity::older())
        persona_fill(g_personas->info[n++], 1000, 5 , 501,
                     "FEEDEEEE-DDDD-CCCC-BBBB-0000000001F5");
      persona_fill(g_personas->info[n++], kPresetProxyPersona, 6 , 0, "systemproxy");
      g_personas->next_id = 2;
      if (identity::watch())
        persona_fill(g_personas->info[n++], kSystemPersona, 4 , 0, "system");
    }
  }
  return g_personas;
}

Sys fileport_makeport(int fd, uint64_t name_out) {
  if (torch::is_writable_fd(fd)) return Sys::fail(d::EPERM_);
  if (!vm::range_in_guest(name_out, sizeof(uint32_t))) return Sys::fail(d::EFAULT_);
  if (kevent::is_kqueue(fd)) return Sys::fail(d::EINVAL_);
  uint64_t key = fileport::keep(fd);
  if (!key) {
    int error = errno;
    static std::atomic<pid_t> warned{0};
    pid_t pid = getpid();
    if (error != EBADF && warned.exchange(pid) != pid)
      logf("ikernel: %s: no fileport for fd %d: %s", g_exe_path, fd, strerror(error));
    return Sys::fail(d::err(error));
  }
  uint32_t name = ipc::kobject_port(mig::Kobj::kFileport, key);
  if (!name || idroid_guest_store32(reinterpret_cast<void*>(name_out), name) < 0) {
    if (name) ipc::port_deallocate(name);
    else fileport::port_gone(key);
    return Sys::fail(name ? d::EFAULT_ : d::ENOMEM_);
  }
  return Sys::ok(0);
}

Sys fileport_makefd(uint32_t name) {
  uint64_t key;
  if (ipc::kobject_of(name, &key) != mig::Kobj::kFileport) return Sys::fail(d::EINVAL_);
  bool duplicated = false;
  int fd = fileport::copy(key, &duplicated);
  if (fd < 0) {
    int error = errno;
    ILOG(kMissing, "fileport_makefd: %s", strerror(error));
    return Sys::fail(d::err(error));
  }
  if (!duplicated) net_fd_received(fd);
  fsevents::fd_received(fd);
  return Sys::ok(static_cast<uint64_t>(fd));
}

Sys persona_call(Ctx& c, const uint64_t* a) {
  uint32_t op = static_cast<uint32_t>(a[0]);
  PersonaTable* t = personas();
  if (!t) return Sys::fail(d::ENOMEM_);
  int32_t about = proc::self_pid();
  if (op == 6 && a[3] && !copy_in(&about, a[3], 4)) return Sys::fail(d::EFAULT_);
  if (op == 10 && a[3] && !copy_in(&about, a[3] + 20, 4)) return Sys::fail(d::EFAULT_);
  uint32_t current = proc::persona_of_pid(about);
  if (op == 4 || op == 5) {
    ThreadHost* th = c.th ? c.th : self_thread();
    uint64_t key = th ? __atomic_load_n(&th->thread_port_key, __ATOMIC_ACQUIRE) : 0;
    if (!key && th && th->thread_port) key = ipc::kobject_key(th->thread_port, mig::Kobj::kThread);
    uint32_t vp = proc::kNoPersona;
    if (key && ipc::thread_voucher_persona_by_key(key, &vp) && vp != proc::kNoPersona)
      current = vp;
  }
  auto id_of_buf = [](const uint8_t* buf) { uint32_t v; memcpy(&v, buf + 4, 4); return v; };
  auto type_of_buf = [](const uint8_t* buf) { int32_t v; memcpy(&v, buf + 8, 4); return v; };
  switch (op) {
    case 1: case 2: {
      if (!a[2]) return Sys::fail(d::EINVAL_);
      uint8_t info[348];
      if (!copy_in(info, a[2], sizeof info)) return Sys::fail(d::EFAULT_);
      uint32_t id;
      {
        shm::Hold h(t->lock);
        if (t->n >= 64) return Sys::fail(d::EINVAL_);
        memcpy(&id, info + 4, 4);
        const bool picked = (id == 0 || id == 0xffffffffu);
        if (picked) id = 1000 + t->next_id;
        memcpy(info + 4, &id, 4);
        if (a[3] && !copy_out(a[3], &id, 4)) return Sys::fail(d::EFAULT_);
        if (picked) ++t->next_id;
        memcpy(t->info[t->n++], info, sizeof info);
      }
      ILOG(kLoad, "persona alloc id %u type %d", id, type_of_buf(info));
      return Sys::ok(0);
    }
    case 3: {
      uint32_t id = 0;
      if (a[3] && !copy_in(&id, a[3], 4)) return Sys::fail(d::EFAULT_);
      shm::Hold h(t->lock);
      for (int i = 0; i < t->n; ++i) {
        if (id_of_buf(t->info[i]) == id) {
          memmove(t->info[i], t->info[i + 1], 348 * (t->n - i - 1));
          --t->n;
          return Sys::ok(0);
        }
      }
      return Sys::fail(d::ESRCH_);
    }
    case 4: case 6: case 10: {
      uint8_t snap[348];
      bool found = false;
      {
        shm::Hold h(t->lock);
        for (int i = 0; i < t->n; ++i) {
          if (id_of_buf(t->info[i]) != current) continue;
          memcpy(snap, t->info[i], sizeof snap);
          found = true;
          break;
        }
      }
      if (!found) return Sys::fail(d::ESRCH_);
      if (op == 4 && a[3] && !copy_out(a[3], &current, 4)) return Sys::fail(d::EFAULT_);
      if (op != 4 && a[2] && !copy_out(a[2], snap, sizeof snap)) return Sys::fail(d::EFAULT_);
      return Sys::ok(0);
    }
    case 5: {
      uint32_t id = 0;
      if (a[3] && !copy_in(&id, a[3], 4)) return Sys::fail(d::EFAULT_);
      if (!id) id = current;
      uint8_t snap[348];
      bool found = false;
      {
        shm::Hold h(t->lock);
        for (int i = 0; i < t->n; ++i) {
          if (id_of_buf(t->info[i]) == id) {
            memcpy(snap, t->info[i], sizeof snap);
            found = true;
            break;
          }
        }
      }
      if (!found) return Sys::fail(d::ESRCH_);
      if (a[2] && !copy_out(a[2], snap, sizeof snap)) return Sys::fail(d::EFAULT_);
      return Sys::ok(0);
    }
    case 7: case 9: {
      if (!a[2] || !a[4]) return Sys::fail(d::EFAULT_);
      uint64_t cap = 0;
      if (!copy_in(&cap, a[4], sizeof cap)) return Sys::fail(d::EFAULT_);
      uint8_t in[344];
      if (!copy_in(in, a[2], sizeof in)) return Sys::fail(d::EFAULT_);
      uint32_t ver = 0, want_id = 0xffffffffu;
      int32_t want_type = 0;
      char want_name[256] = {};
      memcpy(&ver, in, 4);
      memcpy(&want_id, in + 4, 4);
      memcpy(&want_type, in + 8, 4);
      memcpy(want_name, in + 88, 255);
      want_name[255] = '\0';
      const bool by_name = want_name[0] != '\0';
      const bool by_id = want_id != 0xffffffffu;
      const bool by_type = want_type > 0 && want_type <= 8;
      if ((ver != 1 && ver != 2) || (want_type != 0 && !by_type) || (!by_name && !by_id && !by_type)) {
        uint64_t zero = 0;
        (void)copy_out(a[4], &zero, sizeof zero);
        return Sys::fail(d::EINVAL_);
      }
      uint32_t matched[64];
      uint64_t found = 0;
      {
        shm::Hold h(t->lock);
        for (int i = 0; i < t->n; ++i) {
          if (by_name && strncmp(reinterpret_cast<const char*>(t->info[i] + 88), want_name, 256) != 0)
            continue;
          if (by_id && id_of_buf(t->info[i]) != want_id) continue;
          if (by_type && type_of_buf(t->info[i]) != want_type) continue;
          matched[found++] = id_of_buf(t->info[i]);
        }
      }
      if (!copy_out(a[4], &found, sizeof found)) return Sys::fail(d::EFAULT_);
      if (found == 0) return Sys::fail(d::ESRCH_);
      const uint64_t ncopy = found < cap ? found : cap;
      if (ncopy && (!a[3] || !copy_out(a[3], matched, ncopy * 4))) return Sys::fail(d::EFAULT_);
      return Sys::ok(0);
    }
    default:
      ILOG(kMissing, "persona op %u", op);
      return Sys::fail(d::ENOTSUP_);
  }
}

}

uint32_t received_persona(uint32_t sent) {
  const uint32_t own = proc::self_persona();
  if (own == sent) return sent;
  PersonaTable* t = personas();
  if (!t) return sent;
  shm::Hold h(t->lock);
  return persona_for_receiver(t->info, t->n, own, sent);
}

int32_t audit_auid_of(int32_t asid) {
  auto* t = audit_table();
  shm::Hold h(t->lock);
  auto* s = audit_find_locked(t, asid ? asid : 100000);
  return s ? s->auid : -1;
}

AuditIdentity audit_identity_of_pid(int32_t pid) {
  shm::Hold change(audit_table()->changes);
  int32_t asid = proc::asid_of_pid(pid);
  return {asid, audit_auid_of(asid)};
}

bool responsible_identity(int32_t pid, proc::ResponsibleProcess* out, int32_t* auid) {
  shm::Hold change(audit_table()->changes);
  if (!proc::responsible_process_of(pid, out)) return false;
  *auid = audit_auid_of(out->asid);
  return true;
}

constexpr int kRebootHaltStatus = 'H', kRebootRestartStatus = 'R';

bool misc_call(Ctx& c, int n, const uint64_t* a, Sys* out) {
  switch (n) {
    case B_reboot: {
      const uint32_t howto = static_cast<uint32_t>(a[0]);
      const bool halt = howto & 0x8;
      const int32_t pid = proc::self_pid();
      logf("ikernel: reboot(%#x) from pid %d: %s", howto, pid, pid != 1 ? "refused" : halt ? "shut down" : "restart");
      if (pid != 1) {
        *out = Sys::fail(d::EPERM_);
        return true;
      }
      char marker[path::kMax + 32];
      int mlen = snprintf(marker, sizeof marker, "%s/../ikernel.reboot", path::root());
      const char* word = halt ? "halt\n" : "restart\n";
      bool written = false;
      if (mlen > 0 && static_cast<size_t>(mlen) < sizeof marker) {
        FILE* f = fopen(marker, "w");
        written = f && fputs(word, f) >= 0;
        if (f && fclose(f) != 0) written = false;
        if (!written) {
          logf("ikernel: %s: %s", marker, strerror(errno));
          unlink(marker);
        }
      }
      const int status = halt ? kRebootHaltStatus : kRebootRestartStatus;
      proc::on_exit(status << 8);
      _exit(status);
    }
    case B_memorystatus_control: {
      *out = proc::memorystatus_control(static_cast<uint32_t>(a[0]), static_cast<int32_t>(a[1]),
                                        static_cast<uint32_t>(a[2]), a[3], a[4]);
      return true;
    }
    case B_memorystatus_get_level:
      if (a[0]) {
        int32_t lvl = proc::memorystatus_level();
        if (!copy_out(a[0], &lvl, 4)) { *out = Sys::fail(d::EFAULT_); return true; }
      }
      *out = Sys::ok();
      return true;
    case B_memorystatus_available_memory:
      *out = Sys::ok(mig::self_limit_bytes_remaining());
      return true;
    case B_record_system_event: {
      const uint32_t type = static_cast<uint32_t>(a[0]);
      const uint32_t subsystem = static_cast<uint32_t>(a[1]);
      char event[event_detail::kEventMax], payload[event_detail::kPayloadMax];
      if (int e = event_detail::read_string(a[2], event, event_detail::kEventMax, copy_in)) {
        ILOG(kTrap, "  record_system_event type %u subsystem %u: event %d", type, subsystem, e);
        *out = Sys::fail(e);
        return true;
      }
      if (int e = event_detail::read_string(a[3], payload, event_detail::kPayloadMax, copy_in)) {
        ILOG(kTrap, "  record_system_event type %u subsystem %u: payload %d", type, subsystem, e);
        *out = Sys::fail(e);
        return true;
      }
      for (char* c = event; *c; ++c)
        if (*c == '\n') *c = ' ';
      for (char* c = payload; *c; ++c)
        if (*c == '\n') *c = ' ';
      ILOG(kLoad, "system event %u/%u from pid %d: %s (%s)", type, subsystem, proc::self_pid(), event, payload);
      *out = Sys::ok();
      return true;
    }
    case B_proc_rlimit_control:
    case B_process_policy:
    case B_proc_uuid_policy:
    case B_usrctl:
    case B_ledger:
    case B_vfs_purge:
    case B_sfi_ctl:
    case B_sfi_pidctl:
    case B_system_override:
    case B_telemetry:
    case B_log_data:
    case B_debug_syscall_reject:
    case B_debug_syscall_reject_config:
    case B_coalition_ledger:
    case B_objc_bp_assist_cfg_np:
    case B_pid_shutdown_sockets:
      *out = Sys::ok(0);
      return true;
    case B_audit: {
      if (proc::cred().euid != 0) { *out = Sys::fail(d::EPERM_); return true; }
      if (a[1] > 32767 ) { *out = Sys::fail(d::EINVAL_); return true; }
      *out = Sys::ok(0);
      return true;
    }
    case B_auditon: {
      const int32_t cmd = static_cast<int32_t>(a[0]);
      const uint32_t len = static_cast<uint32_t>(a[2]);
      if (cmd == 32 ) {
        if (!a[1] || len < 48) { *out = Sys::fail(d::EINVAL_); return true; }
        int32_t req = 0;
        if (!copy_in(&req, a[1] + 36, 4)) { *out = Sys::fail(d::EFAULT_); return true; }
        AuditSession snap{};
        {
          auto* t = audit_table();
          shm::Hold h(t->lock);
          auto* s = audit_find_locked(t, req ? req : proc::asid());
          if (!s) { *out = Sys::fail(d::EINVAL_); return true; }
          snap = *s;
        }
        *out = copy_out_audit_addr(snap, a[1], len) ? Sys::ok(0) : Sys::fail(d::EFAULT_);
        return true;
      }
      if (cmd == 39 ) {
        if (!a[1] || len < 8) { *out = Sys::fail(d::EINVAL_); return true; }
        uint64_t fl;
        {
          auto* t = audit_table();
          shm::Hold h(t->lock);
          auto* s = audit_find_locked(t, proc::asid());
          fl = s ? s->flags : 0;
        }
        if (!copy_out(a[1], &fl, 8)) { *out = Sys::fail(d::EFAULT_); return true; }
        *out = Sys::ok(0);
        return true;
      }
      if (cmd == 40 ) {
        if (!a[1] || len < 8) { *out = Sys::fail(d::EINVAL_); return true; }
        uint64_t fl = 0;
        if (!copy_in(&fl, a[1], 8)) { *out = Sys::fail(d::EFAULT_); return true; }
        auto* t = audit_table();
        shm::Hold change(t->changes);
        shm::Hold h(t->lock);
        auto* s = audit_alloc_locked(t, proc::asid());
        if (s) s->flags = fl;
        *out = Sys::ok(0);
        return true;
      }
      if (cmd == 28 ) {
        if (!a[1] || len < 56) { *out = Sys::fail(d::EINVAL_); return true; }
        int32_t pid = 0;
        if (!copy_in(&pid, a[1], 4)) { *out = Sys::fail(d::EFAULT_); return true; }
        AuditSession snap{};
        {
          auto* t = audit_table();
          shm::Hold change(t->changes);
          int32_t id = proc::asid_of_pid(pid);
          shm::Hold h(t->lock);
          auto* s = audit_find_locked(t, id);
          if (!s) { *out = Sys::fail(d::EINVAL_); return true; }
          snap = *s;
        }
        *out = copy_out_audit_pinfo_addr(snap, a[1] + 4, len - 4) ? Sys::ok(0) : Sys::fail(d::EFAULT_);
        return true;
      }
      *out = Sys::ok(0);
      return true;
    }
    case B_setaudit_addr: {
      uint8_t addr[48];
      if (!a[0] || a[1] < sizeof addr) { *out = Sys::fail(d::EINVAL_); return true; }
      if (!copy_in(addr, a[0], sizeof addr)) { *out = Sys::fail(d::EFAULT_); return true; }
      int32_t asid;
      memcpy(&asid, addr + 36, 4);
      const bool assign = asid == -1  || asid == 0 ;
      auto* t = audit_table();
      shm::Hold change(t->changes);
      audit_make_room(t, asid);
      {
        shm::Hold h(t->lock);
        if (assign) {
          do {
            asid = t->next_asid;
            t->next_asid = asid == INT32_MAX ? 100001 : asid + 1;
          } while (audit_find_locked(t, asid));
        }
        auto* s = audit_alloc_locked(t, asid);
        if (!s) { *out = Sys::fail(d::ENOMEM_); return true; }
        memcpy(&s->auid, addr + 0, 4);
        memcpy(&s->mask_s, addr + 4, 4);
        memcpy(&s->mask_f, addr + 8, 4);
        memcpy(s->termid, addr + 12, 24);
        memcpy(&s->flags, addr + 40, 8);
      }
      proc::set_asid(asid);
      if (assign) {
        memcpy(addr + 36, &asid, 4);
        if (!copy_out(a[0], addr, sizeof addr)) { *out = Sys::fail(d::EFAULT_); return true; }
      }
      *out = Sys::ok();
      return true;
    }
    case B_identitysvc:
      if (a[0] == 2) {
        uint32_t never = 0;
        syscall(SYS_futex, &never, 128 , 0, nullptr);
        *out = Sys::fail(d::EINTR_);
      } else {
        *out = Sys::ok(0);
      }
      return true;
    case B_audit_session_join: {
      shm::Hold change(audit_table()->changes);
      uint64_t asid = 0;
      if (ipc::kobject_of(static_cast<uint32_t>(a[0]), &asid) == mig::Kobj::kAuditSession && asid) {
        proc::set_asid(static_cast<int32_t>(asid));
        *out = Sys::ok(asid);
      } else {
        *out = Sys::ok(static_cast<uint64_t>(proc::asid()));
      }
      return true;
    }
    case B_work_interval_ctl: {
      const uint32_t op = static_cast<uint32_t>(a[0]);
      struct CreateParams { uint64_t id; uint32_t port, flags; };
      switch (op) {
        case 4: {
          if (!a[2] || a[3] < sizeof(CreateParams)) { *out = Sys::fail(d::EINVAL_); return true; }
          CreateParams p;
          if (!copy_in(&p, a[2], sizeof p)) { *out = Sys::fail(d::EFAULT_); return true; }
          static std::atomic<uint32_t> next{1};
          p.id = static_cast<uint64_t>(getpid()) << 32 | next.fetch_add(1);
          p.port = (p.flags & 0x1 ) ? ipc::kobject_port(mig::Kobj::kWorkInterval, p.flags) : 0;
          if (!copy_out(a[2], &p, sizeof p)) {
            if (p.port) ipc::port_deallocate(p.port);
            *out = Sys::fail(d::EFAULT_);
            return true;
          }
          *out = Sys::ok(0);
          return true;
        }
        case 9: {
          uint64_t flags = 0;
          if (!a[2] || a[3] < sizeof(CreateParams) ||
              ipc::kobject_of(static_cast<uint32_t>(a[1]), &flags) != mig::Kobj::kWorkInterval) {
            *out = Sys::fail(d::EINVAL_);
            return true;
          }
          CreateParams p{0, static_cast<uint32_t>(a[1]), static_cast<uint32_t>(flags)};
          if (!copy_out(a[2], &p, sizeof p)) { *out = Sys::fail(d::EFAULT_); return true; }
          *out = Sys::ok(0);
          return true;
        }
        case 1: *out = Sys::fail(d::ENOTSUP_); return true;
        default:
          *out = Sys::ok(0);
          return true;
      }
    }
    case B_iopolicysys: {
      static std::atomic<int32_t> g_iopol[3][32]{};
      thread_local int32_t t_iopol[32]{};
      if (!a[1]) { *out = Sys::fail(d::EFAULT_); return true; }
      int32_t p[3];
      if (!copy_in(p, a[1], sizeof p)) { *out = Sys::fail(d::EFAULT_); return true; }
      int32_t scope = p[0], type = p[1], policy = p[2];
      if (scope < 0 || scope > 2 || type < 0 || type >= 32) { *out = Sys::fail(d::EINVAL_); return true; }
      if (a[0] == 2) {
        if (scope == 1) t_iopol[type] = policy;
        else g_iopol[scope][type].store(policy, std::memory_order_relaxed);
      } else if (a[0] == 1) {
        int32_t v = scope == 1 ? t_iopol[type] : g_iopol[scope][type].load(std::memory_order_relaxed);
        if (!copy_out(a[1] + 8, &v, 4)) { *out = Sys::fail(d::EFAULT_); return true; }
      } else {
        *out = Sys::fail(d::EINVAL_);
        return true;
      }
      *out = Sys::ok(0);
      return true;
    }
    case B_coalition: {
      if (a[0] == 1 && a[1]) {
        uint64_t id = g_next_coalition.fetch_add(1);
        if (!copy_out(a[1], &id, 8)) { *out = Sys::fail(d::EFAULT_); return true; }
      }
      *out = Sys::ok(0);
      return true;
    }
    case B_coalition_info: {
      uint32_t flavor = static_cast<uint32_t>(a[0]);
      if (!a[1] || !a[3]) { *out = Sys::fail(d::EFAULT_); return true; }
      const uint32_t euid = proc::cred().euid;
      if (identity::ios() && euid != 0) {
        *out = Sys::fail(d::EPERM_);
        return true;
      }
      uint64_t cid = 0;
      uint64_t bufsize = 0;
      if (!copy_in(&cid, a[1], 8) || !copy_in(&bufsize, a[3], 8)) {
        *out = Sys::fail(d::EFAULT_);
        return true;
      }
      if (flavor == 2 || flavor == 3) {
        if (euid != 0) { *out = Sys::fail(d::EPERM_); return true; }
        bool exists_any = false;
        proc::coalition_pids(cid, false, 0, nullptr, 0, &exists_any);
        *out = Sys::fail(exists_any ? d::ENOTSUP_ : d::ESRCH_);
        return true;
      }
      if (flavor != 1) {
        *out = Sys::fail(d::EINVAL_);
        return true;
      }
      int32_t pids[proc::kMaxProcs];
      bool exists_any = false;
      int count = proc::coalition_pids(cid, euid != 0, euid, pids, proc::kMaxProcs, &exists_any);
      if (count <= 0) {
        *out = Sys::fail(exists_any ? d::EPERM_ : d::ESRCH_);
        return true;
      }
      uint64_t cru[45] = {};
      cru[0] = static_cast<uint64_t>(count);
      uint64_t total_cpu = 0, total_read = 0, total_written = 0, total_fp = 0;
      for (int i = 0; i < count; ++i) {
        int hp = proc::host_pid_of(pids[i]);
        if (hp <= 0) continue;
        uint8_t task[96] = {};
        task_counters(hp, task, false);
        uint64_t u = 0, s = 0;
        memcpy(&u, task + 16, 8);
        memcpy(&s, task + 24, 8);
        total_cpu += u + s;
        auto io = proc::disk_io(hp);
        total_read += io.read;
        total_written += io.written;
        proc::Memory m{};
        if (proc::memory(hp, m)) total_fp += m.footprint();
      }
      cru[3] = total_cpu;
      cru[6] = total_read;
      cru[7] = total_written;
      cru[11] = total_cpu * 40;
      cru[12] = total_written;
      cru[23] = 7;
      cru[40] = total_fp;
      size_t want = sizeof cru;
      size_t n = bufsize < want ? static_cast<size_t>(bufsize) : want;
      if (a[2] && n && !copy_out(a[2], cru, n)) {
        *out = Sys::fail(d::EFAULT_);
        return true;
      }
      uint64_t out_sz = n;
      if (!copy_out(a[3], &out_sz, 8)) {
        *out = Sys::fail(d::EFAULT_);
        return true;
      }
      *out = Sys::ok(0);
      return true;
    }
    case B_coalition_policy_set: {
      char value[16];
      if (!trap::entitlement(g_exe_path, "com.apple.private.coalition-policy", value, sizeof value)) {
        *out = Sys::fail(d::EPERM_);
        return true;
      }
      int e = proc::coalition_policy_set(static_cast<uint64_t>(a[0]), static_cast<uint32_t>(a[1]),
                                         static_cast<uint32_t>(a[2]));
      *out = e ? Sys::fail(d::err(e)) : Sys::ok(0);
      return true;
    }
    case B_persona:
      *out = persona_call(c, a);
      return true;
    case B_fileport_makeport:
      *out = fileport_makeport(static_cast<int>(a[0]), a[1]);
      return true;
    case B_fileport_makefd:
      *out = fileport_makefd(static_cast<uint32_t>(a[0]));
      return true;
    case B_csrctl:
      if (a[0] == 1  && a[1] && a[2] >= 4) {
        uint32_t cfg = 0;
        *out = copy_out(a[1], &cfg, 4) ? Sys::ok(0) : Sys::fail(d::EFAULT_);
      } else {
        *out = Sys::fail(d::EPERM_);
      }
      return true;
    case B_audit_session_self: {
      shm::Hold change(audit_table()->changes);
      *out = Sys::ok(ipc::kobject_port(mig::Kobj::kAuditSession, static_cast<uint64_t>(proc::asid())));
      return true;
    }
    case B_audit_session_port: {
      if (!a[1]) { *out = Sys::fail(d::EFAULT_); return true; }
      uint32_t port = 0;
      {
        shm::Hold change(audit_table()->changes);
        int32_t req = static_cast<int32_t>(a[0]);
        uint64_t asid = (req > 0) ? static_cast<uint64_t>(req) : static_cast<uint64_t>(proc::asid());
        port = ipc::kobject_port(mig::Kobj::kAuditSession, asid);
      }
      if (!copy_out(a[1], &port, 4)) {
        ipc::port_deallocate(port);
        *out = Sys::fail(d::EFAULT_);
        return true;
      }
      *out = Sys::ok(0);
      return true;
    }
    case B_getauid: {
      int32_t auid = audit_identity_of_pid(proc::self_pid()).auid;
      if (!a[0] || !copy_out(a[0], &auid, 4)) { *out = Sys::fail(d::EFAULT_); return true; }
      *out = Sys::ok(0);
      return true;
    }
    case B_setauid: {
      if (proc::cred().euid != 0) { *out = Sys::fail(d::EPERM_); return true; }
      int32_t auid = -1;
      if (!a[0] || !copy_in(&auid, a[0], 4)) { *out = Sys::fail(d::EFAULT_); return true; }
      auto* t = audit_table();
      shm::Hold change(t->changes);
      shm::Hold h(t->lock);
      auto* s = audit_alloc_locked(t, proc::asid());
      if (!s) { *out = Sys::fail(d::ENOMEM_); return true; }
      s->auid = auid;
      *out = Sys::ok(0);
      return true;
    }
    case B_getaudit_addr:
      if (a[1]) {
        AuditSession snap{};
        {
          auto* t = audit_table();
          shm::Hold h(t->lock);
          auto* s = audit_find_locked(t, proc::asid());
          if (s) {
            snap = *s;
          } else {
            snap.auid = -1;
            snap.asid = proc::asid();
          }
        }
        if (!copy_out_audit_addr(snap, a[0], a[1])) {
          *out = Sys::fail(d::EFAULT_);
          return true;
        }
      }
      *out = Sys::ok();
      return true;
    case B_kas_info:
      *out = Sys::fail(d::ENOTSUP_);
      return true;
    case B_stack_snapshot_with_config:
    case B_microstackshot:
    case B_grab_pgo_data:
      *out = Sys::fail(d::ENOTSUP_);
      return true;
    case B_thread_selfusage: {
      struct timespec ts {};
      uint64_t ticks = 0;
      if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) == 0 && ts.tv_sec >= 0 && ts.tv_nsec >= 0) {
        ticks = static_cast<uint64_t>(ts.tv_sec) * commpage::kFrequency +
                static_cast<uint64_t>(ts.tv_nsec) * commpage::kTimebaseDenom /
                    commpage::kTimebaseNumer;
      }
      *out = Sys::ok(ticks ? ticks : 1);
      return true;
    }
    case B_thread_selfcounts:
      if (a[2] && (!a[1] || !zero_guest(a[1], a[2]))) { *out = Sys::fail(d::EFAULT_); return true; }
      *out = Sys::ok();
      return true;
    case B_os_fault_with_payload: {
      char reason[256] = {};
      if (a[4]) {
        for (size_t i = 0; i + 1 < sizeof reason; ++i) {
          char ch = 0;
          if (!copy_in(&ch, a[4] + i, 1) || !ch) break;
          reason[i] = ch;
        }
      }
      logf("ikernel: os_fault_with_payload ns %llu code %#llx: %s", (unsigned long long)a[0],
           (unsigned long long)a[1], reason);
      *out = Sys::ok();
      return true;
    }
    case B_gethostuuid: {
      if (!copy_out(a[0], device_id::uuid_bytes(identity::mac()), 16)) {
        *out = Sys::fail(d::EFAULT_);
        return true;
      }
      *out = Sys::ok();
      return true;
    }
    case B_getrusage: {
      const int who = static_cast<int>(a[0]);
      if (who != RUSAGE_SELF && who != RUSAGE_CHILDREN) { *out = Sys::fail(d::EINVAL_); return true; }
      struct rusage ru;
      if (who == RUSAGE_CHILDREN) proc::children_usage(&ru);
      else if (getrusage(who, &ru) != 0) { *out = Sys::fail(d::err(errno)); return true; }
      if (a[1]) {
        uint8_t darwin[144];
        d::rusage_from_linux(ru, darwin);
        if (!copy_out(a[1], darwin, sizeof darwin)) { *out = Sys::fail(d::EFAULT_); return true; }
      }
      *out = Sys::ok();
      return true;
    }
    case B_setrlimit:
      *out = Sys::ok();
      return true;
    case B_sigpending: {
      const uint32_t pending = guest_sigpending(c.th);
      if (!copy_out(a[0], &pending, sizeof pending)) { *out = Sys::fail(d::EFAULT_); return true; }
      *out = Sys::ok();
      return true;
    }
    case B_task_read_for_pid: {
      auto fail = [&](int err) {
        uint32_t zero = 0;
        copy_out(a[2], &zero, sizeof zero);
        *out = Sys::fail(err);
        return true;
      };
      int32_t pid = static_cast<int32_t>(a[1]);
      if (pid == 0) return fail(d::EPERM_);
      if (static_cast<uint32_t>(a[0]) != ipc::kTaskName) return fail(d::EINVAL_);
      int task = pid > 0 ? proc::task_of_pid(pid) : -1;
      if (task < 0) return fail(d::ESRCH_);
      if (proc::cred().euid != 0 && pid != proc::self_pid()) return fail(d::EPERM_);
      uint64_t handle = (static_cast<uint64_t>(static_cast<uint32_t>(pid)) << 32) |
                        static_cast<uint32_t>(task);
      uint32_t name = ipc::kobject_port(mig::Kobj::kTaskInfo, handle);
      if (!copy_out(a[2], &name, sizeof name)) {
        ipc::port_deallocate(name);
        *out = Sys::fail(d::EFAULT_);
      } else {
        *out = Sys::ok();
      }
      return true;
    }
    case B_task_inspect_for_pid:
      *out = Sys::fail(d::EPERM_);
      return true;
    default:
      return false;
  }
}

}
