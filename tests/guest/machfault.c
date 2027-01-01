// SPDX-License-Identifier: GPL-3.0-or-later

#include <assert.h>
#include <mach/mach.h>
#include <mach/notify.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

static uint64_t trap(int n, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5,
                     uint64_t a6, uint64_t a7) {
  register uint64_t x0 asm("x0") = a0;
  register uint64_t x1 asm("x1") = a1;
  register uint64_t x2 asm("x2") = a2;
  register uint64_t x3 asm("x3") = a3;
  register uint64_t x4 asm("x4") = a4;
  register uint64_t x5 asm("x5") = a5;
  register uint64_t x6 asm("x6") = a6;
  register uint64_t x7 asm("x7") = a7;
  register int64_t x16 asm("x16") = -n;
  asm volatile("svc #0x80"
               : "+r"(x0)
               : "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5), "r"(x6), "r"(x7), "r"(x16)
               : "cc", "memory");
  return x0;
}
#define T(n, ...) trap(n, __VA_ARGS__)

#define KERN_MEM_ERROR 10u
#define KERN_FAIL 5u
#define KERN_BAD_NAME 15u
#define KERN_INVALID_ARG 4u
#define BAD_ADDR_ERRNO 14u
#define SEND_MSG_TOO_SMALL 0x10000008u
#define SEND_INVALID_DATA 0x10000002u
#define RCV_INVALID_ARGUMENTS 0x10004013u
#define RCV_TIMED_OUT 0x10004003u
#define MSG_SEND 1u
#define MSG_RCV 2u
#define MSG_VECTOR 0x100000000ull

static uint32_t names_in_use(void) {
  ipc_info_space_basic_t space = {0};
  assert(mach_port_space_basic_info(mach_task_self(), &space) == KERN_SUCCESS);
  return space.iisb_table_inuse;
}

static void unreturned_ports(uint64_t bad, uint64_t ro) {
  mach_port_t self = mach_task_self();
  mach_port_options_t send = {.flags = MPO_INSERT_SEND_RIGHT}, plain = {0};
  uint32_t used = names_in_use();
  for (int i = 0; i < 100; ++i) {
    assert(T(24, self, (uint64_t)(uintptr_t)&send, 0, bad, 0, 0, 0, 0) == KERN_MEM_ERROR);
    assert(T(24, self, (uint64_t)(uintptr_t)&plain, 0, ro, 0, 0, 0, 0) == KERN_MEM_ERROR);
  }
  assert(names_in_use() == used);
}

static void unreturned_previous(uint64_t bad) {
  mach_port_t self = mach_task_self(), task = MACH_PORT_NULL;
  int hold[2];
  assert(pipe(hold) == 0);
  pid_t child = fork();
  assert(child >= 0);
  if (child == 0) {
    char c;
    close(hold[1]);
    read(hold[0], &c, 1);
    _exit(0);
  }
  close(hold[0]);
  assert(T(45, self, child, (uint64_t)(uintptr_t)&task, 0, 0, 0, 0, 0) == 0 && task != MACH_PORT_NULL);

  mach_port_name_t watched = 0, first = 0, second = 0, probe = 0, prev = 0;
  assert(mach_port_allocate(task, MACH_PORT_RIGHT_RECEIVE, &watched) == KERN_SUCCESS);
  assert(mach_port_allocate(self, MACH_PORT_RIGHT_RECEIVE, &first) == KERN_SUCCESS);
  assert(mach_port_allocate(self, MACH_PORT_RIGHT_RECEIVE, &second) == KERN_SUCCESS);
  assert(mach_port_request_notification(task, watched, MACH_NOTIFY_NO_SENDERS, 1, first,
                                        MACH_MSG_TYPE_MAKE_SEND_ONCE, &prev) == KERN_SUCCESS && prev == 0);

  mach_port_name_t spare = 0, untouched = 7;
  assert(mach_port_allocate(self, MACH_PORT_RIGHT_RECEIVE, &spare) == KERN_SUCCESS);
  assert(T(77, task, 0x7777777, MACH_NOTIFY_NO_SENDERS, 1, spare, MACH_MSG_TYPE_MAKE_SEND_ONCE, bad, 0) ==
         KERN_BAD_NAME);
  assert(T(77, task, 0x7777777, MACH_NOTIFY_NO_SENDERS, 1, spare, MACH_MSG_TYPE_MAKE_SEND_ONCE,
           (uint64_t)(uintptr_t)&untouched, 0) == KERN_BAD_NAME && untouched == 7);
  assert(mach_port_mod_refs(self, spare, MACH_PORT_RIGHT_RECEIVE, -1) == KERN_SUCCESS);

  enum { kSpan = 64 };
  mach_port_name_t same[kSpan];
  int n = 0;
  assert(mach_port_allocate(self, MACH_PORT_RIGHT_RECEIVE, &probe) == KERN_SUCCESS);
  for (int i = 0; i < 60000; ++i) {
    mach_port_name_t dead = 0;
    assert(mach_port_allocate(task, MACH_PORT_RIGHT_DEAD_NAME, &dead) == KERN_SUCCESS);
    if ((dead >> 8) > (probe >> 8) + kSpan) break;
    if ((dead >> 8) > (probe >> 8)) same[n++] = dead;
  }
  assert(n > 0);

  uint32_t used = names_in_use();
  assert(T(77, task, watched, MACH_NOTIFY_NO_SENDERS, 1, second, MACH_MSG_TYPE_MAKE_SEND_ONCE, bad, 0) ==
         KERN_MEM_ERROR);
  assert(names_in_use() == used);
  struct {
    mach_msg_header_t header;
    uint8_t rest[64];
  } msg;
  assert(mach_msg(&msg.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof msg, first, 1000, MACH_PORT_NULL) ==
         MACH_MSG_SUCCESS);
  assert(msg.header.msgh_id == MACH_NOTIFY_SEND_ONCE);
  for (int i = 0; i < n; ++i) {
    mach_port_type_t type = 0;
    assert(mach_port_type(task, same[i], &type) == KERN_SUCCESS && type == MACH_PORT_TYPE_DEAD_NAME);
  }

  close(hold[1]);
  assert(waitpid(child, NULL, 0) == child);
  assert(mach_port_deallocate(self, task) == KERN_SUCCESS);
  assert(mach_port_mod_refs(self, first, MACH_PORT_RIGHT_RECEIVE, -1) == KERN_SUCCESS);
  assert(mach_port_mod_refs(self, second, MACH_PORT_RIGHT_RECEIVE, -1) == KERN_SUCCESS);
  assert(mach_port_mod_refs(self, probe, MACH_PORT_RIGHT_RECEIVE, -1) == KERN_SUCCESS);
}

int main(void) {
  size_t page = (size_t)getpagesize();
  uint8_t* bad = mmap(NULL, page, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
  assert(bad != MAP_FAILED);
  uint64_t* ro = mmap(NULL, page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
  assert(ro != MAP_FAILED);
  uint64_t b = (uint64_t)(uintptr_t)bad;
  mach_port_t self = mach_task_self();

  uint32_t tb[2] = {0, 0};
  assert(T(89, (uint64_t)(uintptr_t)tb, 0, 0, 0, 0, 0, 0, 0) == 0 && tb[0] != 0 && tb[1] != 0);
  assert(T(89, b, 0, 0, 0, 0, 0, 0, 0) == 0);

  uint64_t addr = 0;
  assert(T(10, self, (uint64_t)(uintptr_t)&addr, page, VM_FLAGS_ANYWHERE, 0, 0, 0, 0) == 0 && addr != 0);
  assert(vm_deallocate(self, addr, page) == KERN_SUCCESS);
  assert(T(10, self, b, page, VM_FLAGS_ANYWHERE, 0, 0, 0, 0) == KERN_MEM_ERROR);
  *ro = 0;
  assert(mprotect(ro, page, PROT_READ) == 0);
  assert(T(10, self, (uint64_t)(uintptr_t)ro, page, VM_FLAGS_ANYWHERE, 0, 0, 0, 0) == KERN_MEM_ERROR);
  assert(mprotect(ro, page, PROT_READ | PROT_WRITE) == 0);

  mach_port_name_t name = 0;
  assert(T(16, self, MACH_PORT_RIGHT_RECEIVE, (uint64_t)(uintptr_t)&name, 0, 0, 0, 0, 0) == 0 && name != 0);
  uint32_t type = 0;
  assert(T(76, self, name, (uint64_t)(uintptr_t)&type, 0, 0, 0, 0, 0) == 0 && (type & MACH_PORT_TYPE_RECEIVE));
  assert(T(76, self, name, b, 0, 0, 0, 0, 0) == KERN_MEM_ERROR);
  assert(T(16, self, MACH_PORT_RIGHT_RECEIVE, b, 0, 0, 0, 0, 0) == KERN_MEM_ERROR);

  uint8_t* two = mmap(NULL, 2 * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
  assert(two != MAP_FAILED);
  assert(mprotect(two + page, page, PROT_NONE) == 0);
  assert(T(89, (uint64_t)(uintptr_t)(two + page - 4), 0, 0, 0, 0, 0, 0, 0) == 0);
  assert(T(10, self, (uint64_t)(uintptr_t)(two + page - 4), page, VM_FLAGS_ANYWHERE, 0, 0, 0, 0) == KERN_MEM_ERROR);
  assert(munmap(two, 2 * page) == 0);

  int32_t pid = -1;
  assert(T(46, self, (uint64_t)(uintptr_t)&pid, 0, 0, 0, 0, 0, 0) == 0 && pid == getpid());
  assert(T(46, self, b, 0, 0, 0, 0, 0, 0) == 0);
  assert(mprotect(ro, page, PROT_READ) == 0);
  assert(T(46, self, (uint64_t)(uintptr_t)ro, 0, 0, 0, 0, 0, 0) == 0);
  assert(mprotect(ro, page, PROT_READ | PROT_WRITE) == 0);

  uint64_t id = 0;
  assert(T(43, 0, 1, (uint64_t)(uintptr_t)&id, 0, 0, 0, 0, 0) == 0 && id != 0);
  assert(T(43, 0, 1, b, 0, 0, 0, 0, 0) == BAD_ADDR_ERRNO);

  assert(T(45, self, getpid(), b, 0, 0, 0, 0, 0) == 0);
  assert(T(44, self, getpid(), b, 0, 0, 0, 0, 0) == 0);
  assert(T(45, self, 0, b, 0, 0, 0, 0, 0) == KERN_FAIL);

  assert(T(11, self, (uint64_t)(uintptr_t)ro, VM_PURGABLE_GET_STATE, b, 0, 0, 0, 0) == KERN_MEM_ERROR);

  uint64_t timer = T(91, 0, 0, 0, 0, 0, 0, 0, 0);
  assert(timer != 0);
  uint64_t left = 1;
  assert(T(94, timer, (uint64_t)(uintptr_t)&left, 0, 0, 0, 0, 0, 0) == 0 && left == 0);
  assert(T(94, timer, b, 0, 0, 0, 0, 0, 0) == KERN_FAIL);
  assert(T(94, name, b, 0, 0, 0, 0, 0, 0) == KERN_INVALID_ARG);
  assert(T(92, timer, 0, 0, 0, 0, 0, 0, 0) == 0);

  mach_port_name_t notifiers[8];
  uint32_t count = 8;
  assert(T(13, (uint64_t)(uintptr_t)notifiers, (uint64_t)(uintptr_t)&count, 0, 0, 0, 0, 0, 0) == 0 && count == 0);
  assert(T(13, (uint64_t)(uintptr_t)notifiers, b, 0, 0, 0, 0, 0, 0) == KERN_MEM_ERROR);

  uint32_t voucher = 7;
  assert(T(70, mach_host_self(), 0, 0, (uint64_t)(uintptr_t)&voucher, 0, 0, 0, 0) == 0 && voucher == 0);
  assert(T(70, mach_host_self(), 0, 0, b, 0, 0, 0, 0) == KERN_MEM_ERROR);
  assert(T(70, mach_host_self(), b, 16, (uint64_t)(uintptr_t)&voucher, 0, 0, 0, 0) == KERN_MEM_ERROR);
  assert(T(70, mach_host_self(), b, 4, (uint64_t)(uintptr_t)&voucher, 0, 0, 0, 0) == KERN_MEM_ERROR);

  assert(T(31, b, MSG_SEND, 24, 0, 0, 0, 0, 0) == SEND_INVALID_DATA);
  assert(T(31, b, MSG_SEND, 8, 0, 0, 0, 0, 0) == SEND_MSG_TOO_SMALL);
  assert(T(31, b, MSG_RCV | 0x100 , 0, 4096, name, 0, 0, 0) == RCV_TIMED_OUT);

  assert(T(47, b, MSG_SEND | MSG_VECTOR, 1ull << 32, 0, 0, 0, 0, 0) == SEND_INVALID_DATA);
  assert(T(47, b, MSG_SEND | MSG_VECTOR, 0, 0, 0, 0, 0, 0) == SEND_MSG_TOO_SMALL);
  assert(T(47, b, MSG_RCV | MSG_VECTOR, 0, 0, 0, (uint64_t)name << 32, 1, 0) == RCV_INVALID_ARGUMENTS);
  uint64_t fake_vec[3] = {b, 0, 24ull | (4096ull << 32)};
  assert(T(47, (uint64_t)(uintptr_t)fake_vec, MSG_SEND | MSG_VECTOR, 0, 0, 0, 0, 0, 0) ==
         SEND_MSG_TOO_SMALL);
  assert(T(47, (uint64_t)(uintptr_t)fake_vec, MSG_RCV | 0x100 | MSG_VECTOR, 0, 0, 0,
           (uint64_t)name << 32, 0, 0) == RCV_INVALID_ARGUMENTS);

  assert(mprotect(ro, page, PROT_READ) == 0);
  unreturned_ports(b, (uint64_t)(uintptr_t)ro);
  assert(mprotect(ro, page, PROT_READ | PROT_WRITE) == 0);
  unreturned_previous(b);

  assert(mach_port_destroy(self, name) == KERN_SUCCESS);
  assert(munmap(bad, page) == 0);
  assert(munmap(ro, page) == 0);
  puts("done");
}
