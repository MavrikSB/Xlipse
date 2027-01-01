// SPDX-License-Identifier: GPL-3.0-or-later

#include "syscalls.h"

#include "../../kernel/ipc.h"
#include "../../kernel/memobj.h"
#include "../../kernel/mig.h"

static constexpr uint32_t kMachPortsRegister = 3403;
static constexpr uint32_t kTaskResume = 3408;
static constexpr uint32_t kTaskGetSpecialPort = 3409;
static constexpr uint32_t kTaskSetSpecialPort = 3410;
static constexpr int32_t kTaskKernelPort = 1;
static constexpr int32_t kKernInvalidArgument = 4;

static constexpr uint32_t kMsghBitsComplex = 0x80000000u;
static constexpr uint32_t kMsgTypeMoveSend = 17;

struct Reply {
  uint8_t bytes[512] = {};
  uint32_t size = 0;

  uint32_t bits() const {
    uint32_t b = 0;
    if (size >= 4) memcpy(&b, bytes, sizeof b);
    return b;
  }
  bool complex() const { return (bits() & kMsghBitsComplex) != 0; }
};

static int32_t reply_ret(const Reply& reply) {
  int32_t ret = -1;
  if (reply.complex() || reply.size < 24 + 8 + 4) return ret;
  memcpy(&ret, reply.bytes + 24 + 8, sizeof ret);
  return ret;
}

static Reply send_raw(mig::Kobj kind, uint64_t kdata, uint32_t id, uint32_t arg, const char* what) {
  mig::Request rq{};
  rq.bits = 0;
  rq.size = 24 + 8 + 4;
  rq.id = id;
  rq.data = reinterpret_cast<const uint8_t*>(&arg);
  rq.data_size = sizeof arg;
  rq.kobj_data = kdata;
  Reply reply;
  uint64_t notifier = 0;
  trap::Ctx c{};
  mig::serve(c, kind, rq, reply.bytes, sizeof reply.bytes, &reply.size, &notifier);
  if (reply.complex()) {
    uint32_t count = 0;
    if (reply.size >= 24 + 4) memcpy(&count, reply.bytes + 24, sizeof count);
    printf("  %-24s kind %-3d kobj_data %-6llu id %u -> complex reply, %u bytes, %u descriptor(s)\n",
           what, static_cast<int>(kind), static_cast<unsigned long long>(kdata), id, reply.size,
           count);
  } else {
    printf("  %-24s kind %-3d kobj_data %-6llu id %u -> ret %d (%u reply bytes)\n", what,
           static_cast<int>(kind), static_cast<unsigned long long>(kdata), id, reply_ret(reply),
           reply.size);
  }
  return reply;
}

static int32_t send_to(mig::Kobj kind, uint64_t kdata, uint32_t id, uint32_t arg, const char* what) {
  return reply_ret(send_raw(kind, kdata, id, arg, what));
}

static bool reply_port(const Reply& reply, uint32_t* name, uint32_t* disposition) {
  if (!reply.complex() || reply.size < 24 + 4 + 12) return false;
  uint32_t count = 0;
  memcpy(&count, reply.bytes + 24, sizeof count);
  if (count != 1) return false;
  memcpy(name, reply.bytes + 28, sizeof *name);
  uint32_t bits = 0;
  memcpy(&bits, reply.bytes + 36, sizeof bits);
  *disposition = bits >> 16;
  return true;
}

int main() {
  setvbuf(stdout, nullptr, _IONBF, 0);
  start("specialporttest");
  ipc::init(static_cast<int32_t>(getpid()));

  printf("this task %d, pid %d, euid %d\n", ipc::current_task(), static_cast<int>(getpid()),
         static_cast<int>(geteuid()));
  const uint32_t self_task_port =
      ipc::task_port_name(ipc::current_task(), static_cast<int32_t>(getpid()));
  uint64_t self_data = 0;
  const mig::Kobj self_kind =
      self_task_port ? ipc::kobject_of(self_task_port, &self_data) : mig::Kobj::kNone;
  printf("  control port %#x: kind %d, kobj_data %llu\n", self_task_port,
         static_cast<int>(self_kind), static_cast<unsigned long long>(self_data));
  expect("the control port is a task port", static_cast<long long>(self_kind),
         static_cast<long long>(mig::Kobj::kTask));
  expect("and it names this task", static_cast<long long>(self_data), ipc::current_task());
  const Reply control =
      send_raw(self_kind, self_data, kTaskGetSpecialPort, kTaskKernelPort, "control get");
  expect("control: task_get_special_port on a task port is answered with a port",
         static_cast<long long>(control.complex()), 1);
  uint32_t control_name = 0, control_disposition = 0;
  const bool one_port = reply_port(control, &control_name, &control_disposition);
  expect("control: the reply moves one port", static_cast<long long>(one_port), 1);
  expect("control: with MOVE_SEND", static_cast<long long>(control_disposition),
         static_cast<long long>(kMsgTypeMoveSend));
  uint64_t control_data = 0;
  const mig::Kobj control_kind =
      control_name ? ipc::kobject_of(control_name, &control_data) : mig::Kobj::kNone;
  expect("control: the port it moves is a task port", static_cast<long long>(control_kind),
         static_cast<long long>(mig::Kobj::kTask));
  expect("control: of this task", static_cast<long long>(control_data), ipc::current_task());

  uint32_t ends[2] = {0, 0};
  ipc::eventlink_create(ends);
  uint64_t end_data = 0;
  const mig::Kobj end_kind = ends[0] ? ipc::kobject_of(ends[0], &end_data) : mig::Kobj::kNone;
  printf("  eventlink end %#x: kind %d, kobj_data %llu\n", ends[0], static_cast<int>(end_kind),
         static_cast<unsigned long long>(end_data));
  expect("an eventlink end carries kobj_data 0", static_cast<long long>(end_data), 0);
  expect("task_get_special_port to an eventlink end is refused",
         send_to(end_kind, end_data, kTaskGetSpecialPort, kTaskKernelPort, "eventlink get"),
         kKernInvalidArgument);
  expect("task_set_special_port to an eventlink end is refused",
         send_to(end_kind, end_data, kTaskSetSpecialPort, 0, "eventlink set"),
         kKernInvalidArgument);
  expect("mach_ports_register to an eventlink end is refused",
         send_to(end_kind, end_data, kMachPortsRegister, 0, "eventlink register"),
         kKernInvalidArgument);
  expect("task_resume to an eventlink end is refused",
         send_to(end_kind, end_data, kTaskResume, 0, "eventlink resume"), kKernInvalidArgument);

  const uint64_t page = guest_pages(4096);
  uint64_t entry_size = 4096;
  uint32_t entry = 0;
  if (page && memobj::make_entry(&entry_size, page, 1 , 0, &entry) == 0 && entry) {
    uint64_t entry_data = 0;
    const mig::Kobj entry_kind = ipc::kobject_of(entry, &entry_data);
    printf("  memory entry %#x: kind %d, kobj_data %llu\n", entry, static_cast<int>(entry_kind),
           static_cast<unsigned long long>(entry_data));
    expect("task_get_special_port to a memory entry is refused",
           send_to(entry_kind, entry_data, kTaskGetSpecialPort, kTaskKernelPort, "mementry get"),
           kKernInvalidArgument);
    expect("task_set_special_port to a memory entry is refused",
           send_to(entry_kind, entry_data, kTaskSetSpecialPort, 0, "mementry set"),
           kKernInvalidArgument);
  } else {
    printf("  memory entry not created (page %llu, entry %#x): the memory-entry cases did not run\n",
           static_cast<unsigned long long>(page), entry);
    ++g_failures;
  }

  return finish();
}
