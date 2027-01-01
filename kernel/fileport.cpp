// SPDX-License-Identifier: GPL-3.0-or-later

#include "fileport.h"
#include "fileport_io.h"

#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "ipc.h"
#include "kevent.h"
#include "log.h"
#include "pidfd.h"
#include "shm.h"
#include "signals.h"
#include "trap.h"

namespace idroid::fileport {
namespace {

constexpr unsigned kSlots = 4096;
struct Entry {
  uint64_t key;
  pid_t owner;
  int fd;
  int task;
  bool queued;
  uint64_t started;
};
struct Table {
  shm::Lock lock;
  uint64_t next;
  Entry entries[kSlots];
};
Table* table;

struct Queue { int send, receive; };
Queue shared[8];
unsigned nshared;

bool private_pair(int& first, int& second, int minimum = kPrivate) {
  int pair[2];
  if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair) < 0) return false;
  first = fcntl(pair[0], F_DUPFD_CLOEXEC, minimum);
  if (first < 0 && minimum > kPrivate) first = fcntl(pair[0], F_DUPFD_CLOEXEC, kPrivate);
  second = fcntl(pair[1], F_DUPFD_CLOEXEC, kPrivate);
  close(pair[0]);
  close(pair[1]);
  if (first >= 0 && second >= 0) return true;
  if (first >= 0) close(first);
  if (second >= 0) close(second);
  first = second = -1;
  return false;
}

int client = -1, server = -1;
int added = -1;
std::mutex server_lock;
struct Held {
  uint64_t key;
  int fd;
};
Held held[kSlots];

std::mutex local_lock;
std::unordered_map<uint64_t, int> owned;
uint64_t started;
void release(int fd) {
  kevent::fd_gone(fd);
  trap::net_fd_closed(fd);
  close(fd);
}

enum class Op : uint32_t { Store, Copy, Drop };
struct Packet {
  uint64_t key;
  Op op;
  int error;
};

bool send_packet(int socket, Packet packet, int first = -1, int second = -1, int flags = 0,
                 int64_t deadline_us = fileport_io::kNoDeadline) {
  iovec iov{&packet, sizeof packet};
  msghdr msg{};
  msg.msg_iov = &iov;
  msg.msg_iovlen = 1;
  int fds[] = {first, second};
  alignas(cmsghdr) char control[CMSG_SPACE(sizeof fds)]{};
  if (first >= 0) {
    size_t len = second >= 0 ? sizeof fds : sizeof(int);
    msg.msg_control = control;
    msg.msg_controllen = CMSG_SPACE(len);
    auto* c = CMSG_FIRSTHDR(&msg);
    c->cmsg_level = SOL_SOCKET;
    c->cmsg_type = SCM_RIGHTS;
    c->cmsg_len = CMSG_LEN(len);
    memcpy(CMSG_DATA(c), fds, len);
  }
  const ssize_t n = fileport_io::sendmsg_deadline(socket, &msg, flags | MSG_NOSIGNAL, deadline_us);
  return n == sizeof packet;
}

struct Received {
  Packet packet{};
  int fds[2] = {-1, -1};
  ~Received() {
    for (int fd : fds) if (fd >= 0) close(fd);
  }
  bool read(int socket, int flags, int64_t deadline_us = fileport_io::kNoDeadline) {
    iovec iov{&packet, sizeof packet};
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof fds)]{};
    msghdr msg{};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = control;
    msg.msg_controllen = sizeof control;
    const ssize_t n = fileport_io::recvmsg_deadline(socket, &msg, flags, deadline_us);
    if (n < 0) return false;
    auto* c = CMSG_FIRSTHDR(&msg);
    if (c && c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS)
      memcpy(fds, CMSG_DATA(c), c->cmsg_len - CMSG_LEN(0));
    if (n == sizeof packet && !(msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC))) return true;
    errno = n ? EMSGSIZE : EPIPE;
    return false;
  }
};

int queue_file(int fd) {
  int pair[2];
  if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair) < 0) return -1;
  int result = send_packet(pair[0], {}, fd) ? fcntl(pair[1], F_DUPFD_CLOEXEC, kPrivate) : -1;
  int error = errno;
  close(pair[0]);
  close(pair[1]);
  errno = error;
  return result;
}

int peek_file(int socket) {
  Received r;
  if (!r.read(socket, MSG_PEEK | MSG_DONTWAIT | MSG_CMSG_CLOEXEC)) return -1;
  int fd = r.fds[0];
  r.fds[0] = -1;
  if (fd < 0) errno = EBADF;
  return fd;
}

int peek_file(int socket, int slot) {
  if (slot < 0) return peek_file(socket);
  std::unique_lock relay(server_lock, std::defer_lock);
  if (server >= 0) relay.lock();
  std::vector<int> holes;
  int minimum = 0;
  int result = -1;
  while (true) {
    int fd = fcntl(socket, F_DUPFD_CLOEXEC, minimum);
    if (fd < 0) break;
    if (fd >= slot) {
      close(fd);
      if (fd == slot) result = peek_file(socket);
      else errno = EBUSY;
      break;
    }
    holes.push_back(fd);
    minimum = fd + 1;
  }
  int error = errno;
  for (int fd : holes) close(fd);
  errno = error;
  return result;
}

void* serve(void*) {
  pollfd p{server, POLLIN, 0};
  for (;;) {
    if (poll(&p, 1, -1) < 0) {
      if (errno == EINTR) continue;
      break;
    }
    std::lock_guard<std::mutex> lock(server_lock);
    Received req;
    if (!req.read(server, MSG_CMSG_CLOEXEC | MSG_DONTWAIT)) {
      if (errno == EAGAIN || errno == EMSGSIZE) continue;
      break;
    }
    auto [key, op, error] = req.packet;
    Held& h = held[key % kSlots];
    int reply = req.fds[0], result = -1;
    if (op == Op::Drop) {
      if (h.key == key && key) {
        close(h.fd);
        h = {};
      }
      continue;
    }
    if (reply < 0) continue;
    if (op == Op::Store) {
      int fd = fcntl(req.fds[1], F_DUPFD_CLOEXEC, kPrivate);
      if (fd < 0) error = errno;
      else {
        if (h.key) close(h.fd);
        h = {key, fd};
      }
    } else if (op == Op::Copy && h.key == key && key) {
      result = h.fd;
    } else {
      error = EBADF;
    }
    send_packet(reply, {key, op, error}, result, -1, MSG_DONTWAIT);
  }
  return nullptr;
}

int request(uint64_t key, Op op, int fd = -1) {
  int pair[2];
  if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair) < 0) return -1;
  const int64_t deadline = fileport_io::deadline_after(fileport_io::kRelayTimeoutUs);
  bool sent = send_packet(client, {key, op, 0}, pair[1], fd, 0, deadline);
  int error = errno;
  close(pair[1]);
  Received reply;
  if (sent) {
    if (!reply.read(pair[0], MSG_CMSG_CLOEXEC, deadline)) error = errno;
    else if (reply.packet.key != key || reply.packet.op != op) error = EIO;
    else error = reply.packet.error;
  }
  close(pair[0]);
  if (error || (op == Op::Copy && reply.fds[0] < 0)) {
    errno = error ? error : EIO;
    return -1;
  }
  if (op == Op::Store) return 0;
  int result = reply.fds[0];
  reply.fds[0] = -1;
  return result;
}

bool can_duplicate() {
  if (!pidfd::allowed(31) || prctl(PR_GET_DUMPABLE, 0, 0, 0, 0) != 1) return false;
  int policy = open("/proc/sys/kernel/yama/ptrace_scope", O_RDONLY | O_CLOEXEC);
  if (policy >= 0) {
    char scope;
    bool restricted = read(policy, &scope, 1) == 1 && scope != '0';
    close(policy);
    if (restricted) return false;
  }
  const uint64_t self = pidfd::start_time(getpid());
  int probe = pidfd::duplicate(getpid(), kLogFd, &self);
  if (probe < 0) return false;
  close(probe);
  return true;
}

}

bool raise_open_files(rlimit& was, rlimit& now) {
  if (getrlimit(RLIMIT_NOFILE, &was)) return false;
  now = was;
  if (was.rlim_cur >= kOpenFiles) return true;
  rlimit want{kOpenFiles, was.rlim_max > kOpenFiles ? was.rlim_max : kOpenFiles};
  if (setrlimit(RLIMIT_NOFILE, &want) && was.rlim_max < kOpenFiles) {
    want = {was.rlim_max, was.rlim_max};
    setrlimit(RLIMIT_NOFILE, &want);
  }
  return getrlimit(RLIMIT_NOFILE, &now) == 0;
}

bool is_endpoint(int fd) {
  if (fd < kPrivate) return false;
  if (fd == client || fd == server || fd == added) return true;
  for (unsigned i = 0; i < nshared; ++i)
    if (fd == shared[i].send || fd == shared[i].receive) return true;
  return false;
}

bool is_internal_fd(int fd) {
  if (fd < kPrivate) return false;
  if (is_endpoint(fd)) return true;
  {
    std::lock_guard<std::mutex> lock(local_lock);
    for (const auto& [k, f] : owned)
      if (f == fd) return true;
  }
  {
    std::lock_guard<std::mutex> lock(server_lock);
    for (const auto& h : held)
      if (h.key && h.fd == fd) return true;
  }
  return false;
}

int add_endpoint(int fd) {
  added = fcntl(fd, F_DUPFD_CLOEXEC, kPrivate);
  const int error = errno;
  close(fd);
  errno = error;
  return added;
}

void init(bool try_pidfd) {
  table = shm::make<Table>();
  for (auto& q : shared) {
    if (!private_pair(q.send, q.receive, nshared ? kPrivate : 2048)) break;
    ++nshared;
  }
  if (try_pidfd && can_duplicate()) return;
  if (private_pair(client, server)) {
    pthread_t t;
    if (!create_host_thread(&t, nullptr, serve, nullptr)) {
      pthread_detach(t);
      return;
    }
    close(client);
    close(server);
    server = client = -1;
  }
  logf("fileport: relay unavailable");
}

void before_fork() {
  local_lock.lock();
  if (server >= 0) server_lock.lock();
}

void after_fork(bool child) {
  if (server >= 0) {
    if (child) {
      close(server);
      server = -1;
      for (auto& h : held) {
        if (!h.key) continue;
        close(h.fd);
        h = {};
      }
    }
    server_lock.unlock();
  }
  if (child) {
    for (auto [key, fd] : owned) close(fd);
    owned.clear();
    started = 0;
  }
  local_lock.unlock();
}

void collect() {
  std::lock_guard<std::mutex> lock(local_lock);
  std::erase_if(owned, [](const auto& item) {
    auto [key, fd] = item;
    {
      shm::Hold hold(table->lock);
      if (table->entries[key % kSlots].key == key) return false;
    }
    release(fd);
    return true;
  });
}

uint64_t keep(int fd) {
  struct stat st;
  if (fstat(fd, &st) < 0) return 0;
  bool queued = S_ISREG(st.st_mode);
  if (queued) {
    shm::Hold hold(table->lock);
    for (unsigned i = 0; i < nshared; ++i) {
      auto& e = table->entries[i];
      if (e.key) continue;
      uint64_t key = ++table->next * kSlots + i;
      e = {key, 0, shared[i].receive, -1, true, 0};
      if (!send_packet(shared[i].send, {key, Op::Store, 0}, fd, -1, MSG_DONTWAIT)) {
        e = {};
        return 0;
      }
      return key;
    }
  }
  int task = ipc::watch_fileports();
  if (task < 0) {
    errno = EAGAIN;
    return 0;
  }
  std::lock_guard<std::mutex> lock(local_lock);
  if (client < 0 && !started && !(started = pidfd::start_time(getpid()))) return 0;
  int copy = queued ? queue_file(fd) : fcntl(fd, F_DUPFD_CLOEXEC, kPrivate);
  if (copy < 0) return 0;
  uint64_t key = 0;
  {
    shm::Hold hold(table->lock);
    for (unsigned i = nshared; i < kSlots; ++i) {
      uint64_t next = ++table->next;
      unsigned slot = nshared + next % (kSlots - nshared);
      auto& e = table->entries[slot];
      if (e.key) continue;
      key = next * kSlots + slot;
      e = {key, getpid(), copy, task, queued, started};
      break;
    }
  }
  if (!key || (client >= 0 && request(key, Op::Store, copy) < 0)) {
    int error = key ? errno : ENFILE;
    if (key) {
      send_packet(client, {key, Op::Drop, 0}, -1, -1, 0,
                  fileport_io::deadline_after(fileport_io::kRelayTimeoutUs));
      shm::Hold hold(table->lock);
      table->entries[key % kSlots] = {};
    }
    close(copy);
    errno = error;
    return 0;
  }
  owned.emplace(key, copy);
  if (!queued) {
    kevent::fd_duplicated(fd, copy);
    trap::necp_duplicated(fd, copy, true, true);
  }
  return key;
}

int copy(uint64_t key, bool* duplicated, int exec_slot) {
  if (duplicated) *duplicated = false;
  std::lock_guard<std::mutex> lock(local_lock);
  auto finish = [](int fd) {
    if (fd >= 0 && trap::record_exec_cloexec) trap::record_exec_cloexec(fd);
    return fd;
  };
  const bool mine = owned.contains(key);
  Entry e;
  int remote = -1;
  int shared_fd = -1;
  {
    shm::Hold hold(table->lock);
    e = table->entries[key % kSlots];
    if (!key || e.key != key) {
      errno = EBADF;
      return -1;
    }
    if (!e.owner) shared_fd = peek_file(e.fd, exec_slot);
    else if (!mine && client < 0) remote = pidfd::duplicate(e.owner, e.fd, &e.started);
  }
  if (!e.owner) return finish(shared_fd);
  if (!mine) {
    if (client >= 0) remote = request(key, Op::Copy);
    if (remote < 0 || !e.queued) return finish(remote);
    if (remote == exec_slot) {
      int moved = fcntl(remote, F_DUPFD_CLOEXEC, 0);
      int error = errno;
      close(remote);
      if (moved < 0) { errno = error; return -1; }
      remote = moved;
    }
    int fd = peek_file(remote, exec_slot);
    int error = errno;
    close(remote);
    errno = error;
    return finish(fd);
  }
  if (e.queued) return finish(peek_file(e.fd, exec_slot));
  int fd = fcntl(e.fd, F_DUPFD_CLOEXEC, 0);
  if (fd >= 0) {
    kevent::fd_duplicated(e.fd, fd);
    trap::necp_duplicated(e.fd, fd);
    if (duplicated) *duplicated = true;
  }
  return finish(fd);
}

void port_gone(uint64_t key) {
  Entry e;
  {
    shm::Hold hold(table->lock);
    auto& slot = table->entries[key % kSlots];
    if (!key || slot.key != key) return;
    e = slot;
    if (!e.owner) {
      Packet packet;
      ssize_t n;
      do n = recv(e.fd, &packet, sizeof packet, MSG_DONTWAIT); while (n < 0 && errno == EINTR);
      if (n == sizeof packet) slot = {};
      return;
    }
    slot = {};
  }
  if (client >= 0) {
    send_packet(client, {key, Op::Drop, 0}, -1, -1, 0,
                fileport_io::deadline_after(fileport_io::kRelayTimeoutUs));
  }
  if (e.owner != getpid()) {
    ipc::notify_fileport_drop(e.task);
  } else {
    std::lock_guard<std::mutex> lock(local_lock);
    if (auto it = owned.find(key); it != owned.end()) {
      release(it->second);
      owned.erase(it);
    }
  }
}

}
