// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstdint>
#include <optional>

#include "mig.h"
#include "trap.h"

namespace idroid::ipc {

inline constexpr uint32_t kTaskName = 0x103;
inline constexpr uint32_t kHostName = 0x203;
inline constexpr uint32_t kHostPrivName = 0x303;
inline constexpr uint32_t kClockName = 0x403;

inline constexpr int kMaxTasks = 512;
inline constexpr uint32_t kMaxTaskRecvPorts = 16384;
void processor_set_counts(uint32_t& tasks, uint32_t& threads);
bool port_space_basic_info(int t, uint32_t& table_size, uint32_t& inuse);

void init(int32_t pid);
int current_task();
int watch_fileports();
void notify_fileport_drop(int task);

int32_t pid_of_task(int t);
void set_task_comm(int task, const char* path_or_comm);
int task_create_for_spawn(int32_t pid, int parent_task, bool inherit_vm = false);
void become_task(int task);
void task_destroy(int task, int32_t pid);
uint32_t task_port_name(int task, int32_t pid);
void set_reclaim_buffer(uint64_t addr, uint64_t size);
bool get_reclaim_buffer(int task, uint64_t* addr, uint64_t* size);
uint32_t task_name_port_name(int task, int32_t expected_pid);
int special_port_get(int task, int which, uint32_t* name);
int special_port_set(int task, int which, uint32_t name);
int host_special_get(int which, uint32_t* name);
int host_special_set(int which, uint32_t name);
int host_request_notification(int type, uint32_t name, uint32_t disposition);
void host_notify(int type);
int registered_get(int task, int which, uint32_t* name);
int registered_set(int task, int which, uint32_t name);

inline constexpr uint32_t kMaxExceptionPorts = 32;
struct ExceptionPorts {
  uint32_t count;
  uint32_t masks[kMaxExceptionPorts];
  uint32_t ports[kMaxExceptionPorts];
  int32_t behaviors[kMaxExceptionPorts];
  int32_t flavors[kMaxExceptionPorts];
};
enum class ExcTarget : uint8_t { kHost, kTask, kThread };
int exception_ports_get(ExcTarget target, uint64_t target_id, int32_t expected_pid, uint32_t mask,
                        ExceptionPorts* out);
int exception_ports_set(ExcTarget target, uint64_t target_id, int32_t expected_pid, uint32_t mask,
                        uint32_t new_port_name, int32_t behavior, int32_t flavor);
int exception_ports_swap(ExcTarget target, uint64_t target_id, int32_t expected_pid, uint32_t mask,
                         uint32_t new_port_name, int32_t behavior, int32_t flavor,
                         ExceptionPorts* out);
inline constexpr uint32_t kThreadState64Words = 68;
bool exception_raise(uint64_t thread_key, uint64_t thread_id, uint32_t type, const int64_t code[2],
                     uint32_t state[kThreadState64Words]);
bool exception_has_handler(uint64_t thread_key, uint32_t type);

bool has_corpse_backtrace_handler();
bool deliver_corpse_backtrace(uint64_t kcdata_slot, int64_t code0, int64_t code1);

int thread_set_voucher_by_key(uint64_t thread_key, uint32_t voucher_name);
bool thread_voucher_persona_by_key(uint64_t thread_key, uint32_t* out_persona);
int thread_get_voucher(uint32_t thread_name, uint32_t* out_voucher_name);
int thread_set_voucher(uint64_t thread_key, uint32_t voucher_name, uint32_t disposition,
                       bool allow_target);

uint32_t semaphore_create(int32_t value);
uint64_t semaphore_destroy(uint32_t name);
uint64_t semaphore_signal(uint32_t name, bool all);
uint64_t semaphore_wait(uint32_t name, int64_t timeout_ns,
                        std::optional<uint32_t> signal_name = std::nullopt,
                        idroid::ThreadHost* cancel_th = nullptr);
int semaphore_waiters(uint32_t name);

void eventlink_create(uint32_t names[2]);
uint64_t eventlink_destroy(uint32_t name);
inline constexpr uint8_t kEventlinkNoThread = 0, kEventlinkThread = 1, kEventlinkOnWait = 2;
uint64_t eventlink_associate(uint32_t name, uint8_t mode);
uint64_t eventlink_signal(uint32_t name);
uint64_t eventlink_wait(uint32_t name, uint64_t* count, bool signal, int64_t timeout_ns);

uint32_t kobject_port(mig::Kobj kind, uint64_t data);
uint32_t io_main_port();
uint32_t calendar_clock_port();
bool audit_session_has_port(int32_t asid);
uint32_t io_object_port(uint64_t node);
void kobject_destroy(uint32_t name);
void kobject_destroy_key(uint64_t key);
mig::Kobj kobject_of(uint32_t name, uint64_t* data = nullptr);
uint64_t kobject_key(uint32_t name, mig::Kobj kind);
uint32_t kobject_copyout_send(uint64_t key, mig::Kobj kind);

enum : uint32_t {
  MACH_MSG_SUCCESS = 0,
  MACH_SEND_INVALID_DATA = 0x10000002,
  MACH_SEND_INVALID_DEST = 0x10000003,
  MACH_SEND_TIMED_OUT = 0x10000004,
  MACH_SEND_INVALID_VOUCHER = 0x10000005,
  MACH_SEND_INTERRUPTED = 0x10000007,
  MACH_SEND_MSG_TOO_SMALL = 0x10000008,
  MACH_SEND_INVALID_RIGHT = 0x1000000a,
  MACH_SEND_TOO_LARGE = 0x1000000e,
  MACH_SEND_INVALID_TYPE = 0x1000000f,
  MACH_SEND_INVALID_HEADER = 0x10000010,
  MACH_RCV_INVALID_NAME = 0x10004002,
  MACH_RCV_TIMED_OUT = 0x10004003,
  MACH_RCV_TOO_LARGE = 0x10004004,
  MACH_RCV_INTERRUPTED = 0x10004005,
  MACH_RCV_PORT_CHANGED = 0x10004006,
  MACH_RCV_INVALID_DATA = 0x10004008,
  MACH_RCV_PORT_DIED = 0x10004009,
};

enum : uint32_t {
  TYPE_SEND = 1u << 16,
  TYPE_RECEIVE = 1u << 17,
  TYPE_SEND_ONCE = 1u << 18,
  TYPE_PORT_SET = 1u << 19,
  TYPE_DEAD_NAME = 1u << 20,
};

uint32_t port_allocate(uint32_t right, int* kr_out = nullptr);
int port_allocate_task(uint32_t task, uint32_t right, uint32_t* name);
int port_extract_right(int task, int32_t expected_pid, uint32_t name, uint32_t disposition,
                       uint32_t* out_name, uint32_t* out_disposition);
inline constexpr int kTaskNoDest = -1, kTaskNotTask = -2;
inline int task_target_error(int t) { return t == kTaskNoDest ? static_cast<int>(MACH_SEND_INVALID_DEST) : 16; }
int task_target(uint32_t task);
int port_deallocate_task(uint32_t task, uint32_t name);
int port_mod_refs_task(uint32_t task, uint32_t name, uint32_t right, int32_t delta);
int port_insert_right_task(uint32_t task, uint32_t name, uint32_t poly, uint32_t disposition);
int port_type_task(uint32_t task, uint32_t name, uint32_t* type);
int port_request_notification_task(uint32_t task, uint32_t name, int32_t msgid, uint32_t sync,
                                   uint32_t notify, uint32_t disposition, uint32_t* previous);
uint32_t port_construct(uint64_t options_ptr, uint64_t context, int* kr_out = nullptr);
int port_destruct(uint32_t name, int32_t srdelta, uint64_t guard);
int port_destroy(int task, uint32_t name, int32_t expected_pid = -1);
int port_deallocate(uint32_t name);
int port_mod_refs(uint32_t name, uint32_t right, int32_t delta);
int port_get_refs(int task, uint32_t name, uint32_t right, uint32_t* refs);
int port_insert_right(uint32_t name, uint32_t poly, uint32_t disposition);
int port_move_member(uint32_t member, uint32_t after);
int port_insert_member(uint32_t name, uint32_t pset);
int port_extract_member(uint32_t name, uint32_t pset);
int port_type(uint32_t name, uint32_t* type);
int port_request_notification(uint32_t name, int32_t msgid, uint32_t sync, uint32_t notify,
                              uint32_t disposition, uint32_t* previous);
int port_get_attributes(uint32_t name, int32_t flavor, uint64_t info, uint64_t count_ptr);
int port_set_attributes(uint32_t name, int32_t flavor, const int32_t* info, uint32_t count);
int port_set_attributes_task(int task, int32_t expected_pid, uint32_t name, int32_t flavor,
                             const int32_t* info, uint32_t count);
int port_get_context(uint32_t name, uint64_t* context);
int port_peek(int task, int32_t expected_pid, uint32_t name, uint32_t trailer_type, uint32_t* seqno,
              uint32_t* size, int32_t* id, uint8_t trailer[68], uint32_t* trailer_bytes);
int port_set_context(uint32_t name, uint64_t context);
bool port_is_receive(uint32_t name);
int port_receive_waiters(int task, uint32_t name);
int port_send_waiters(int task, uint32_t name);

inline constexpr uint32_t kMaxSendSize = 48u * 1024 * 1024 - 68;

struct MsgArgs {
  uint64_t options;
  uint32_t bits, send_size, remote, local, voucher, id;
  uint64_t buf;
  uint32_t rcv_size;
  uint32_t rcv_name;
  uint64_t timeout_ms;
  uint64_t aux;
};
uint64_t mach_msg(trap::Ctx& c, const MsgArgs& m);

uint64_t kernel_send(uint32_t dest_name, uint32_t dest_disposition, const uint8_t* msg, uint32_t size,
                     uint64_t reply_notifier = 0);

uint64_t io_interest_create(uint32_t wake_port, uint64_t service_node);
uint64_t io_matching_create(uint32_t wake_port, uint32_t iterator);
void io_interest_cancel(uint64_t key);
bool io_interest_alive(uint64_t key);
bool io_interest_notify(uint64_t key, uint32_t msg_id, const void* body, uint32_t size);

bool peek(uint32_t name, uint32_t* size, uint32_t* member_name = nullptr, uint64_t key = 0);
inline constexpr uint32_t trailer_size(uint64_t options) {
  constexpr uint32_t kSizes[8] = {8, 12, 20, 52, 60, 68, 68, 68};
  return kSizes[(options >> 24) & 7];
}
uint64_t receive_into(uint32_t name, uint64_t options, uint64_t buf, uint32_t size,
                      uint32_t* out_size, uint32_t* out_member = nullptr,
                      bool* out_more = nullptr, uint64_t key = 0);

using ReadyHook = void (*)(uint64_t cookie);
using ReadyBatchHook = void (*)(const uint64_t* cookies, int n);
uint64_t ready_hook_key(uint32_t name);
uint64_t set_ready_hook(uint32_t name, ReadyHook hook, uint64_t cookie);
void set_ready_batch_hook(ReadyBatchHook hook);
void clear_ready_hook(uint32_t name, uint64_t cookie);

uint32_t mk_timer_create();
int mk_timer_destroy(uint32_t name);
int mk_timer_arm(uint32_t name, uint64_t deadline_abs);
int mk_timer_cancel(uint32_t name, uint64_t* result_time);

}
