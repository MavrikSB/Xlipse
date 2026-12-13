// SPDX-License-Identifier: GPL-3.0-or-later

#include <mach/mach.h>
#include <mach/memory_entry.h>
#include <sys/wait.h>
#include <unistd.h>

#include "abi.h"

static mach_port_t entry_of(vm_address_t region, int flags, memory_object_size_t bytes) {
  memory_object_size_t size = bytes;
  mach_port_t e = MACH_PORT_NULL;
  vm_prot_t prot = VM_PROT_READ | VM_PROT_WRITE | flags | (region ? 0 : MAP_MEM_NAMED_CREATE);
  return mach_make_memory_entry_64(mach_task_self(), &size, region, prot, &e, MACH_PORT_NULL) ? MACH_PORT_NULL : e;
}

static mach_port_t entry(vm_address_t region, int flags) { return entry_of(region, flags, 0x4000); }

static mach_port_t child_token(const int hold[2], pid_t* pid) {
  mach_port_t self = mach_task_self(), rcv = MACH_PORT_NULL, bs = MACH_PORT_NULL;
  mach_port_allocate(self, MACH_PORT_RIGHT_RECEIVE, &rcv);
  mach_port_insert_right(self, rcv, rcv, MACH_MSG_TYPE_MAKE_SEND);
  task_get_bootstrap_port(self, &bs);
  task_set_bootstrap_port(self, rcv);
  *pid = fork();
  if (*pid == 0) {
    mach_port_t to = MACH_PORT_NULL;
    task_id_token_t token = MACH_PORT_NULL;
    task_get_bootstrap_port(mach_task_self(), &to);
    task_create_identity_token(mach_task_self(), &token);
    struct {
      mach_msg_header_t h;
      mach_msg_body_t b;
      mach_msg_port_descriptor_t d;
    } m = {0};
    m.h.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0) | MACH_MSGH_BITS_COMPLEX;
    m.h.msgh_size = sizeof m;
    m.h.msgh_remote_port = to;
    m.b.msgh_descriptor_count = 1;
    m.d.name = token;
    m.d.disposition = MACH_MSG_TYPE_COPY_SEND;
    m.d.type = MACH_MSG_PORT_DESCRIPTOR;
    mach_msg(&m.h, MACH_SEND_MSG, sizeof m, 0, MACH_PORT_NULL, 0, MACH_PORT_NULL);
    char c;
    close(hold[1]);
    read(hold[0], &c, 1);
    _exit(0);
  }
  task_set_bootstrap_port(self, bs);
  struct {
    mach_msg_header_t h;
    mach_msg_body_t b;
    mach_msg_port_descriptor_t d;
    mach_msg_trailer_t t;
  } r = {0};
  kern_return_t kr = *pid > 0 ? mach_msg(&r.h, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof r, rcv, 10000, MACH_PORT_NULL) : 1;
  return kr ? MACH_PORT_NULL : r.d.name;
}

static void own(const char* key, mach_port_t e, mach_port_t owner, int tag, int flags) {
  REC(key, "kr=%d", mach_memory_entry_ownership(e, owner, tag, flags));
}

int main(void) {
  mach_port_t self = mach_task_self();
  mach_port_t tagged = entry(0, MAP_MEM_LEDGER_TAGGED);
  REC("a ledger-tagged entry", "%s", tagged ? "made" : "none");
  own("tagged, tag default", tagged, self, VM_LEDGER_TAG_DEFAULT, 0);
  own("tagged, tag media", tagged, self, VM_LEDGER_TAG_MEDIA, 0);
  own("tagged, tag graphics", tagged, self, VM_LEDGER_TAG_GRAPHICS, 0);
  own("tagged, tag max", tagged, self, VM_LEDGER_TAG_MAX, 0);
  own("tagged, tag unchanged", tagged, self, VM_LEDGER_TAG_UNCHANGED, 0);
  own("tagged, tag none", tagged, self, VM_LEDGER_TAG_NONE, 0);
  own("tagged, tag network", tagged, self, VM_LEDGER_TAG_NETWORK, 0);
  own("tagged, tag past max", tagged, self, VM_LEDGER_TAG_MAX + 1, 0);
  own("tagged, tag -2", tagged, self, -2, 0);
  own("tagged, flag no footprint", tagged, self, VM_LEDGER_TAG_MEDIA, VM_LEDGER_FLAG_NO_FOOTPRINT);
  own("tagged, flag no footprint for debug", tagged, self, VM_LEDGER_TAG_MEDIA, VM_LEDGER_FLAG_NO_FOOTPRINT_FOR_DEBUG);
  own("tagged, tag past max, flag no footprint", tagged, self, VM_LEDGER_TAG_MAX + 1, VM_LEDGER_FLAG_NO_FOOTPRINT);
  own("tagged, flag from kernel", tagged, self, VM_LEDGER_TAG_MEDIA, VM_LEDGER_FLAG_FROM_KERNEL);
  own("tagged, flag high bit", tagged, self, VM_LEDGER_TAG_MEDIA, (int)0x80000000);

  own("tagged, owner none", tagged, MACH_PORT_NULL, VM_LEDGER_TAG_MEDIA, 0);
  task_id_token_t token = MACH_PORT_NULL;
  kern_return_t kr = task_create_identity_token(self, &token);
  REC("an identity token", "kr=%d", kr);
  if (!kr) {
    own("tagged, owner this task's identity token", tagged, token, VM_LEDGER_TAG_MEDIA, 0);
    mach_port_deallocate(self, token);
  }
  mach_port_t recv = MACH_PORT_NULL;
  mach_port_allocate(self, MACH_PORT_RIGHT_RECEIVE, &recv);
  mach_port_insert_right(self, recv, recv, MACH_MSG_TYPE_MAKE_SEND);
  own("tagged, owner a port that is no task", tagged, recv, VM_LEDGER_TAG_MEDIA, 0);
  int hold[2];
  pipe(hold);
  pid_t pid = 0;
  mach_port_t other = child_token(hold, &pid);
  REC("another task's identity token", "%s", other ? "got" : "none");
  if (other) {
    own("tagged, owner another task's identity token", tagged, other, VM_LEDGER_TAG_MEDIA, 0);
    own("tagged, owner another task's identity token, tag past max", tagged, other, VM_LEDGER_TAG_MAX + 1, 0);
  }
  close(hold[1]);
  if (pid > 0) waitpid(pid, NULL, 0);

  mach_port_t purgeable = entry(0, MAP_MEM_PURGABLE);
  REC("a purgeable entry", "%s", purgeable ? "made" : "none");
  own("purgeable, tag media", purgeable, self, VM_LEDGER_TAG_MEDIA, 0);
  own("purgeable, tag none", purgeable, self, VM_LEDGER_TAG_NONE, 0);

  mach_port_t plain = entry(0, 0);
  REC("an entry of an object of its own", "%s", plain ? "made" : "none");
  own("plain, tag media", plain, self, VM_LEDGER_TAG_MEDIA, 0);

  vm_address_t addr = 0;
  vm_allocate(self, &addr, 0x4000, VM_FLAGS_ANYWHERE);
  mach_port_t region = entry(addr, 0), region_tagged = entry(addr, MAP_MEM_LEDGER_TAGGED);
  REC("a region's entries", "%s", region && region_tagged ? "made" : "none");
  own("region, tag media", region, self, VM_LEDGER_TAG_MEDIA, 0);
  own("region asked ledger-tagged, tag media", region_tagged, self, VM_LEDGER_TAG_MEDIA, 0);

  memory_object_size_t size = 0x4000;
  mach_port_t sub = MACH_PORT_NULL;
  kr = mach_make_memory_entry_64(self, &size, 0, VM_PROT_READ | VM_PROT_WRITE, &sub, tagged);
  REC("a sub-entry of the tagged entry", "kr=%d", kr);
  if (!kr) own("sub-entry of tagged, tag media", sub, self, VM_LEDGER_TAG_MEDIA, 0);
  mach_port_t big = entry_of(0, MAP_MEM_LEDGER_TAGGED, 0x8000);
  vm_address_t at = 0;
  kr = vm_map(self, &at, 0x8000, 0, VM_FLAGS_ANYWHERE, big, 0, FALSE, VM_PROT_READ | VM_PROT_WRITE,
              VM_PROT_READ | VM_PROT_WRITE, VM_INHERIT_DEFAULT);
  REC("a mapping of a tagged entry", "kr=%d", kr);
  if (!kr) {
    mach_port_t whole = entry_of(at, 0, 0x8000);
    REC("a region over a whole tagged mapping", "%s", whole ? "made" : "none");
    own("region over a whole tagged mapping, tag media", whole, self, VM_LEDGER_TAG_MEDIA, 0);
    mach_port_t half = entry(at, 0);
    REC("a region over half a tagged mapping", "%s", half ? "made" : "none");
    own("region over half a tagged mapping, tag media", half, self, VM_LEDGER_TAG_MEDIA, 0);
  }

  own("entry this task", self, self, VM_LEDGER_TAG_MEDIA, 0);
  own("entry this task, flag no footprint", self, self, VM_LEDGER_TAG_MEDIA, VM_LEDGER_FLAG_NO_FOOTPRINT);
  REC("entry none", "kr=%#x", mach_memory_entry_ownership(MACH_PORT_NULL, self, VM_LEDGER_TAG_MEDIA, 0));
  ABI_END();
  return 0;
}
