// SPDX-License-Identifier: GPL-3.0-or-later

#include "bluetooth.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <iterator>
#include <mutex>
#include <utility>

#include "signals.h"

namespace idroid::bluetooth {

bool supported(const char* machine, const char* build, const char* socket) {
  return !strcmp(machine, "iPhone14,7") && !strcmp(build, "24B156") &&
         socket && *socket == '/' && strlen(socket) < sizeof(sockaddr_un::sun_path);
}

namespace {

using Clock = std::chrono::steady_clock;
constexpr auto never = Clock::time_point::max();

struct Controller {
  uint8_t address[6] = {2, 0, 0, 0x7a, 0xd2, 2};
  uint8_t name[248]{}, device_class[3]{}, eir[241]{};
  uint8_t inquiry_mode = 0, pairing = 0, page_scan = 0, le_host = 0;
  uint8_t remaining = 0;
  bool inquiry_complete = true, results[3] = {true, true, false};
  bool pairing_events = false;
  bool scanning = false, meta_events = false, reports = false;
  bool enhanced_complete = false, listed = false;
  uint8_t filter[7]{};
  Clock::time_point inquiry = never;

  unsigned command(unsigned opcode, const uint8_t* p, unsigned n, uint8_t* event) {
    event[0] = 4;
    event[1] = 0x0e;
    event[2] = 4;
    event[3] = 1;
    event[4] = opcode;
    event[5] = opcode >> 8;
    auto& status = event[6];
    uint8_t* data = event + 7;
    auto read = [&](const void* bytes, unsigned size) {
      if (n) status = 0x12;
      else {
        memcpy(data, bytes, size);
        event[2] += size;
      }
    };
    auto write = [&](void* dest, unsigned size) {
      if (n != size) status = 0x12;
      else memcpy(dest, p, n);
    };
    auto set = [&](uint8_t& dest, uint8_t max) {
      if (n != 1 || *p > max) status = 0x12;
      else dest = *p;
    };
    auto required = [&](unsigned size) {
      if (n != size) status = 0x12;
      return !status;
    };
    switch (opcode) {
      case 0x0c03:
        if (required(0)) {
          Controller reset;
          memcpy(reset.address, address, sizeof address);
          *this = reset;
        }
        break;
      case 0x1001: {
        constexpr uint8_t version[] = {9, 0, 0, 9, 15, 0, 0, 0};
        read(version, sizeof version);
        break;
      }
      case 0x1002:
        if (required(0)) {
          data[0] = 0xb3;
          data[1] = 0xcf;
          data[2] = 0xa9;
          data[4] = 0x80;
          data[5] = 0xc4;
          data[7] = 0xc3;
          data[9] = 0x33;
          data[10] = 0x60;
          data[11] = 0x02;
          data[12] = 0xc0;
          data[14] = 0xe8;
          data[15] = 0x02;
          data[17] = 0x63;
          data[18] = 0x88;
          data[19] = 0x03;
          data[20] = 0x18;
          data[24] = 0x40;
          data[25] = 0x17;
          data[26] = 0xec;
          data[27] = 0xa3;
          data[28] = 0x08;
          data[37] = 0x80;
          event[2] += 64;
        }
        break;
      case 0x1003: case 0x1004: {
        bool extended = opcode == 0x1004;
        if (!required(extended ? 1 : 0)) break;
        unsigned page = extended ? p[0] : 0;
        if (page > 2) { status = 0x12; break; }
        if (extended) {
          *data++ = page;
          *data++ = 2;
          event[2] += 2;
        }
        if (!page) {
          data[0] = 0x04;
          data[3] = 0x40;
          data[4] = 0x40;
          data[6] = 0x09;
          data[7] = 0x80;
        } else if (page == 1) data[0] = pairing | le_host;
        event[2] += 8;
        break;
      }
      case 0x1005: case 0x2002:
        if (required(0)) {
          data[0] = 251;
          data[opcode == 0x1005 ? 3 : 2] = 4;
          event[2] += opcode == 0x1005 ? 7 : 3;
        }
        break;
      case 0x1009: read(address, sizeof address); break;
      case 0x0c01:
        if (required(8)) {
          inquiry_complete = p[0] & 1;
          results[0] = p[0] & 2;
          results[1] = p[4] & 2;
          results[2] = p[5] & 0x40;
          pairing_events = (p[0] & 0x5c) == 0x5c && (p[2] & 0xc0) == 0xc0 && (p[6] & 0x27) == 0x27;
          meta_events = p[7] & 0x20;
        }
        break;
      case 0x2001:
        if (required(8)) {
          reports = p[0] & 2;
          enhanced_complete = p[1] & 2;
        }
        break;
      case 0x0c13: write(name, sizeof name); break;
      case 0x0c14: read(name, sizeof name); break;
      case 0x0c19: read(&page_scan, 1); break;
      case 0x0c1a: set(page_scan, 3); break;
      case 0x0c23: read(device_class, sizeof device_class); break;
      case 0x0c24: write(device_class, sizeof device_class); break;
      case 0x0c31: case 0x0c5b: required(1); break;
      case 0x0c33: required(7); break;
      case 0x0c44: read(&inquiry_mode, 1); break;
      case 0x0c45: set(inquiry_mode, 2); break;
      case 0x0c51: read(eir, sizeof eir); break;
      case 0x0c52: write(eir, sizeof eir); break;
      case 0x0c55: read(&pairing, 1); break;
      case 0x0c56: set(pairing, 1); break;
      case 0x0c6d:
        if (required(2)) {
          if (p[0] > 1 || p[1] > 1) status = 0x12;
          else le_host = (p[0] << 1) | (p[1] << 2);
        }
        break;
      case 0x2003: case 0x201c:
        if (required(0)) {
          if (opcode == 0x201c) {
            data[0] = 0x70;
            data[2] = 0xc0;
            data[3] = 0x03;
          }
          event[2] += 8;
        }
        break;
      case 0x2005: required(6); break;
      case 0x200f:
        if (required(0)) { data[0] = 1; ++event[2]; }
        break;
      case 0x2010:
        if (required(0)) listed = false;
        break;
      case 0x2011: case 0x2012:
        if (!required(7) || p[0] > 1) status = 0x12;
        else if (opcode == 0x2011) {
          if (listed && memcmp(filter, p, 7)) status = 7;
          else { memcpy(filter, p, 7); listed = true; }
        } else if (!listed || memcmp(filter, p, 7)) status = 0x02;
        else listed = false;
        break;
      case 0x2018:
        if (required(0)) {
          if (getrandom(data, 8, 0) != 8) status = 3;
          event[2] += 8;
        }
        break;
      case 0x200b:
        if (required(7)) {
          unsigned interval = p[1] | p[2] << 8;
          unsigned window = p[3] | p[4] << 8;
          if (scanning) status = 0x0c;
          else if (*p > 1 || interval > 0x4000 || window < 4 || window > interval || p[5] > 1 || p[6])
            status = 0x12;
        }
        break;
      case 0x200c:
        if (required(2)) {
          if (*p > 1 || p[1] > 1) status = 0x12;
          else scanning = *p;
        }
        break;
      case 0x0401:
        if (!required(5) || !p[3] || p[3] > 0x30) status = 0x12;
        else if (inquiry != never) status = 0x0c;
        else {
          inquiry = Clock::now() + std::chrono::milliseconds(1280 * p[3]);
          remaining = p[4];
        }
        event[1] = 0x0f;
        event[3] = status;
        event[4] = 1;
        event[5] = 1;
        event[6] = 4;
        break;
      case 0x0402:
        if (required(0)) {
          if (inquiry == never) status = 0x0c;
          inquiry = never;
        }
        break;
      case 0xfc01: write(address, sizeof address); break;
      case 0xfce2:
        if (n < 4 || n > 251) status = 0x12;
        else { memcpy(data, p, n); event[2] += n; }
        break;
      case 0xfe29:
        if (required(9)) {
          if (p[0] > 1 && p[0] != 0x19) status = 0x12;
          else scanning = p[0] != 0;
        }
        break;
      case 0xfe37: required(12); break;
      case 0xfe3b:
        if (required(1)) event[2] += 248;
        break;
      default: status = 1;
    }
    return 3u + event[2];
  }

  bool discovering() const { return scanning && meta_events && reports; }
  bool inquiring() const { return inquiry != never && results[inquiry_mode]; }
};

ssize_t send_panel(int fd, const void* p, size_t n) {
  ssize_t k;
  do { k = send(fd, p, n, MSG_NOSIGNAL); } while (k < 0 && errno == EINTR);
  return k;
}

int connect_panel(char notice = 0, const uint8_t* target = nullptr) {
  sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  if (!socket_path || strlen(socket_path) >= sizeof addr.sun_path) return -1;
  strcpy(addr.sun_path, socket_path);
  int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  if (fd < 0) return -1;
  ucred peer{};
  socklen_t size = sizeof peer;
  uint8_t request[8] = {uint8_t(notice)};
  if (notice == 'C') {
    std::reverse_copy(target, target + 6, request + 1);
  } else if (target) {
    std::reverse_copy(target + 1, target + 7, request + 1);
    request[7] = target[0];
  }
  ssize_t length = notice == 'C' ? 7 : target ? 8 : 1;
  if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) ||
      getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) || peer.uid != getuid() ||
      (notice && send_panel(fd, request, length) != length)) {
    close(fd);
    return -1;
  }
  return fd;
}

unsigned advertisement(const uint8_t* record, size_t n, uint8_t* out) {
  if (n < 9 || n > 9 + 62 || record[6] > 1 || record[7] > 1) return 0;
  const int rssi = static_cast<int8_t>(record[8]);
  if (rssi < -127 || (rssi > 20 && rssi != 127)) return 0;
  const uint8_t* p = record + 9;
  const uint8_t* end = record + n;
  unsigned length = 0;
  for (unsigned part = 0; part < 2; ++part) {
    const uint8_t* start = p;
    while (p < end && *p) {
      unsigned field = 1u + *p;
      if (field > 31 || field > static_cast<unsigned>(end - p)) return 0;
      if ((p - start) + field > 31) break;
      p += field;
    }
    unsigned size = p - start;
    if (!part && end - start > 31 && !*p &&
        std::all_of(p, start + 31, [](uint8_t b) { return b == 0; }))
      p = start + 31;
    const bool response = p < end && *p;
    if (!size && !response) break;
    if (part && response) return 0;
    uint8_t* event = out + length;
    event[0] = 4;
    event[1] = 0x3e;
    event[2] = 12 + size;
    event[3] = 2;
    event[4] = 1;
    if (part) event[5] = 4;
    else if (record[7]) event[5] = 0;
    else event[5] = response ? 2 : 3;
    event[6] = record[6];
    std::reverse_copy(record, record + 6, event + 7);
    event[13] = size;
    memcpy(event + 14, start, size);
    event[14 + size] = record[8];
    length += 15 + size;
    if (!response) break;
  }
  return length;
}

bool classic_record(const uint8_t* record, size_t n, unsigned prefix) {
  return n > prefix && n <= prefix + 248 && !(record[6] & 3) &&
         !std::all_of(record, record + 6, [](uint8_t b) { return b == 0; }) &&
         !std::all_of(record, record + 6, [](uint8_t b) { return b == 0xff; }) &&
         !std::any_of(record + prefix, record + n, [](uint8_t b) { return b < 32 || b == 127; });
}

unsigned inquiry_result(unsigned mode, const uint8_t* record, size_t n, uint8_t* out) {
  if (!classic_record(record, n, 10)) return 0;
  int rssi = static_cast<int8_t>(record[9]);
  if (rssi < -127 || rssi > 20) return 0;
  out[0] = 4;
  out[1] = mode == 2 ? 0x2f : mode == 1 ? 0x22 : 2;
  out[2] = mode == 2 ? 255 : 15;
  out[3] = 1;
  std::reverse_copy(record, record + 6, out + 4);
  out[10] = 1;
  memcpy(out + (mode ? 12 : 13), record + 6, 3);
  if (mode) out[17] = record[9];
  if (mode == 2) {
    const uint8_t* name = record + 10;
    size_t length = n - 10;
    if (length > 238) {
      length = 238;
      while (length && (name[length] & 0xc0) == 0x80) --length;
      if (!length) return 0;
    }
    out[18] = 1 + length;
    out[19] = length == n - 10 ? 9 : 8;
    memcpy(out + 20, name, length);
  }
  return 3u + out[2];
}

bool send_event(int fd, const uint8_t* p, size_t n) {
  ssize_t k;
  do { k = write(fd, p, n); } while (k < 0 && errno == EINTR);
  return k == static_cast<ssize_t>(n);
}

struct ClassicPairing {
  enum Stage { Idle, Paging, Request, Key, Capability, Confirm, Verify, Disconnect, Audio } stage = Idle;
  Clock::time_point deadline = never;
  uint8_t address[6]{}, name[248]{};
  bool outgoing = false, routing = false, resume = false, encrypted = false;
  bool serial_peer = false;
  uint8_t key_size = 0;
  uint16_t flush_timeout = 0;
  uint8_t pdu[1004]{};
  unsigned used = 0;
  uint8_t info[10]{};

  bool acl(int events, int panel, const uint8_t* p) {
    constexpr uint8_t credit[] = {4, 19, 5, 1, 1,0, 1,0};
    if (!send_event(events, credit, sizeof credit)) return false;
    if (!outgoing) return true;
    unsigned len = p[3];
    if (p[2] == 0 || p[2] == 0x20) used = 0;
    else if (p[2] != 0x10 || !used) return finish(events);
    if (!len || len > sizeof pdu - used) return finish(events);
    memcpy(pdu + used, p + 5, len);
    used += len;
    if (used < 4) return true;
    unsigned total = 4u + (pdu[0] | pdu[1] << 8);
    if (total > sizeof pdu || used > total) return finish(events);
    if (used < total) return true;
    used = 0;
    if (stage != Audio) {
      if (total == sizeof info && pdu[2] == 1 && !pdu[3] && pdu[4] == 10)
        memcpy(info, pdu, sizeof info);
      return true;
    }
    if (!encrypted && (pdu[3] || (pdu[2] != 1 && pdu[2] != 0x40))) return finish(events);
    return send_panel(panel, pdu, total) == static_cast<ssize_t>(total) || finish(events);
  }

  bool receive(int events, int panel) {
    uint8_t frame[5 + 251] = {2,1,0x20};
    ssize_t n = recv(panel, frame + 5, 251, MSG_TRUNC);
    if (n < 0 && (errno == EINTR || errno == EAGAIN)) return true;
    if (n < 4 || n > 251 || frame[5] + 4 != n || frame[6]) return finish(events);
    frame[3] = n;
    return send_event(events, frame, 5 + n);
  }

  bool ready(int events, int panel, uint8_t size, bool serial) {
    if (!outgoing || stage != Verify || serial != serial_peer ||
        (size < 7 && !(serial && !size)) || size > 16 || Clock::now() >= deadline)
      return finish(events);
    key_size = size;
    if (resume) {
      stage = Audio;
      deadline = never;
    } else if (!finish(events, true)) return false;
    return stage != Audio || !info[0] ||
           send_panel(panel, info, sizeof info) == static_cast<ssize_t>(sizeof info) || finish(events);
  }

  bool connected(int events) {
    uint8_t up[] = {4, 3, 11, 0, 1,0, 0,0,0,0,0,0, 1,0};
    memcpy(up + 6, address, 6);
    uint8_t request[9] = {4, 0x17, 6};
    memcpy(request + 3, address, 6);
    stage = Key;
    deadline = Clock::now() + std::chrono::seconds(30);
    return send_event(events, up, sizeof up) && send_event(events, request, sizeof request);
  }

  bool start(int events, const uint8_t* record, size_t n) {
    if (stage == Paging) {
      if (!std::equal(address, address + 6, std::make_reverse_iterator(record + 6))
          || (!serial_peer && (record[7] & 31) != 4)) return finish(events);
      memcpy(name, record + 9, n - 9);
      return connected(events);
    }
    *this = {};
    std::reverse_copy(record, record + 6, address);
    memcpy(name, record + 9, n - 9);
    uint8_t request[] = {4, 4, 10, 0,0,0,0,0,0, 0,0,0, 1};
    memcpy(request + 3, address, 6);
    memcpy(request + 9, record + 6, 3);
    stage = Request;
    deadline = Clock::now() + std::chrono::seconds(30);
    return send_event(events, request, sizeof request);
  }

  bool finish(int events, bool verified = false, uint8_t pageError = 0x05) {
    Stage previous = std::exchange(stage, Idle);
    deadline = never;
    if (previous == Idle) return true;
    if (previous == Request || previous == Paging) {
      uint8_t rejected[] = {4, 3, 11, pageError, 0,0, 0,0,0,0,0,0, 1,0};
      if (previous == Request) rejected[3] = 0x0f;
      memcpy(rejected + 6, address, 6);
      return send_event(events, rejected, sizeof rejected);
    }
    if (!resume && previous >= Capability && previous <= Verify) {
      uint8_t key[26] = {4, 0x18, 23};
      memcpy(key + 3, address, 6);
      key[25] = 4;
      bool success = previous == Verify && verified && getrandom(key + 9, 16, 0) == 16;
      uint8_t complete[] = {4, 0x36, 7, uint8_t(success ? 0 : 5), 0,0,0,0,0,0};
      memcpy(complete + 4, address, 6);
      if (!send_event(events, complete, sizeof complete)) return false;
      if (success) {
        if (!send_event(events, key, sizeof key)) return false;
        if (outgoing) {
          stage = Audio;
          return true;
        }
        stage = Disconnect;
        deadline = Clock::now() + std::chrono::seconds(1);
        return true;
      }
    }
    constexpr uint8_t down[] = {4, 5, 4, 0, 1,0, 0x13};
    return send_event(events, down, sizeof down);
  }

  static bool handles(unsigned op) {
    return op == 0x0406 || (op >= 0x0408 && op <= 0x040c) || op == 0x0419 ||
           op == 0x0411 || op == 0x0413 || op == 0x0c27 || op == 0x0c28 || op == 0x0c37 || op == 0x1408 ||
           op == 0x040f || op == 0x041b || op == 0x041d || op == 0x0809 || op == 0x080d ||
           (op >= 0x042b && op <= 0x042d) || op == 0x0434;
  }

  bool command(int events, int panel, unsigned op, const uint8_t* p, unsigned n) {
    auto status = [&](uint8_t error) {
      uint8_t reply[] = {4, 15, 4, error, 1, uint8_t(op), uint8_t(op >> 8)};
      return send_event(events, reply, sizeof reply);
    };
    if (op == 0x0406) {
      if (n != 3) return status(0x12);
      if (stage < Key || p[0] != 1 || p[1]) return status(2);
      return status(0) && finish(events);
    }
    bool matches = stage != Idle && n >= 6 && !memcmp(p, address, 6);
    if (op == 0x0408) {
      uint8_t reply[13] = {4, 14, 10, 1, 8, 4};
      if (n != 6) reply[6] = 0x12;
      else {
        memcpy(reply + 7, p, 6);
        if (!matches || stage != Paging) reply[6] = 2;
      }
      return send_event(events, reply, sizeof reply) && (reply[6] || finish(events, false, 2));
    }
    if (op == 0x0411 || op == 0x0413) {
      bool auth = op == 0x0411;
      if (n != (auth ? 2u : 3u) || (!auth && p[2] > 1)) return status(0x12);
      if (stage != Audio || p[0] != 1 || p[1]) return status(2);
      if (!auth && !p[2]) return status(0x0c);
      if (!status(0)) return false;
      if (auth) {
        constexpr uint8_t done[] = {4,6,3,0,1,0};
        return send_event(events, done, sizeof done);
      }
      constexpr uint8_t change[] = {4,8,4,0,1,0,1};
      encrypted = true;
      return send_event(events, change, sizeof change);
    }
    if (op == 0x0c27 || op == 0x0c28) {
      bool read = op == 0x0c27;
      uint8_t reply[] = {4,14,uint8_t(read ? 8 : 6),1,uint8_t(op),0x0c,0,0,0,0,0};
      if (n != (read ? 2u : 4u)) reply[6] = 0x12;
      else {
        memcpy(reply + 7, p, 2);
        if (stage < Key || p[0] != 1 || p[1]) reply[6] = 2;
        else if (read) {
          reply[9] = flush_timeout;
          reply[10] = flush_timeout >> 8;
        } else if (p[3] > 7) reply[6] = 0x12;
        else flush_timeout = p[2] | p[3] << 8;
      }
      return send_event(events, reply, 3 + reply[2]);
    }
    if (op == 0x0c37 || op == 0x1408) {
      bool size = op == 0x1408;
      uint8_t reply[] = {4,14,uint8_t(size ? 7 : 6),1,uint8_t(op),uint8_t(op >> 8),0,1,0,0};
      if (n != (size ? 2u : 4u)) reply[6] = 0x12;
      else if (stage < Key || p[0] != 1 || p[1]) reply[6] = 2;
      else if (size) {
        if (!encrypted) reply[6] = 0x0c;
        else if (!key_size) reply[6] = 0x11;
        else reply[9] = key_size;
      }
      return send_event(events, reply, 3 + reply[2]);
    }
    if (op == 0x0809 || op == 0x080d) {
      bool role = op == 0x0809;
      uint8_t reply[] = {4, 14, uint8_t(role ? 7 : 6), 1, uint8_t(op), 8, 0, 1,0, 0};
      if (n != (role ? 2u : 4u)) reply[6] = 0x12;
      else if (stage < Key || p[0] != 1 || p[1]) reply[6] = 2;
      return send_event(events, reply, 3 + reply[2]);
    }
    if (op == 0x040f || op == 0x041b || op == 0x041d) {
      if (n != (op == 0x040f ? 4u : 2u)) return status(0x12);
      if (stage < Key || p[0] != 1 || p[1]) return status(2);
      if (!status(0)) return false;
      if (op == 0x040f) {
        uint8_t changed[] = {4, 29, 5, 0, 1,0, p[2],p[3]};
        return send_event(events, changed, sizeof changed);
      }
      uint8_t features[] = {4, 11, 11, 0, 1,0, uint8_t(outgoing ? 4 : 0),0,0,0x40,0,0,9,0};
      constexpr uint8_t version[] = {4, 12, 8, 0, 1,0, 9, 0xff,0xff, 0,0};
      return op == 0x041b ? send_event(events, features, sizeof features)
                          : send_event(events, version, sizeof version);
    }
    if (op == 0x0409 || op == 0x040a) {
      if (n != 7 || (op == 0x0409 && p[6] > 1)) return status(0x12);
      if (!matches || stage != Request) return status(2);
      if (!status(0)) return false;
      if (op == 0x040a) return finish(events);
      return connected(events);
    }
    if (op == 0x0419) {
      if (n != 10) return status(0x12);
      if (!matches) return status(2);
      uint8_t remote[258] = {4, 7, 255, 0};
      memcpy(remote + 4, address, 6);
      memcpy(remote + 10, name, sizeof name);
      return status(0) && send_event(events, remote, sizeof remote);
    }
    unsigned length;
    Stage expected;
    switch (op) {
      case 0x040b: length = 22; expected = Key; break;
      case 0x040c: length = 6; expected = Key; break;
      case 0x042b: length = 9; expected = Capability; break;
      case 0x0434: length = 7; expected = Capability; break;
      default: length = 6; expected = Confirm; break;
    }
    uint8_t reply[13] = {4, 14, 10, 1, uint8_t(op), 4};
    if (n >= 6) memcpy(reply + 7, p, 6);
    if (n != length || (op == 0x042b && (p[6] > 4 || p[7] > 3 || p[8] > 5))) reply[6] = 0x12;
    else if (!matches || stage != expected) reply[6] = 0x0c;
    if (!send_event(events, reply, sizeof reply)) return false;
    if (reply[6]) return true;
    if (op == 0x040c && !resume) {
      uint8_t remote[] = {4, 0x32, 9, 0,0,0,0,0,0, 3,0,4};
      memcpy(remote + 3, address, 6);
      uint8_t local[9] = {4, 0x31, 6};
      memcpy(local + 3, address, 6);
      stage = Capability;
      return send_event(events, remote, sizeof remote) && send_event(events, local, sizeof local);
    }
    if (op == 0x042b) {
      uint8_t confirm[13] = {4, 0x33, 10};
      memcpy(confirm + 3, address, 6);
      stage = Confirm;
      return send_event(events, confirm, sizeof confirm);
    }
    if (op == 0x040b && outgoing) resume = true;
    if (op == 0x042c || (op == 0x040b && resume)) {
      uint8_t extra;
      ssize_t peek;
      do { peek = recv(panel, &extra, 1, MSG_PEEK); } while (peek < 0 && errno == EINTR);
      if (peek >= 0 || errno != EAGAIN) return finish(events);
      stage = Verify;
      if (send_panel(panel, "?", 1) == 1) return true;
    }
    return finish(events);
  }
};

struct Central {
  enum { Idle, Initiating, Connected } stage = Idle;
  int panel = -1;
  uint8_t peer[7]{};
  Clock::time_point deadline = never;

  void reset() {
    if (panel >= 0) close(std::exchange(panel, -1));
    stage = Idle;
    deadline = never;
  }

  bool complete(int events, uint8_t error) {
    uint8_t result[34] = {4, 62, 31, 10, error, 2};
    memcpy(result + 8, peer, sizeof peer);
    result[27] = 24;
    result[31] = 72;
    if (error) reset();
    else { stage = Connected; deadline = never; }
    return send_event(events, result, sizeof result);
  }

  bool end(int events, uint8_t reason) {
    if (stage == Initiating) {
      if (panel >= 0) close(std::exchange(panel, -1));
      deadline = never;
      return true;
    }
    reset();
    uint8_t down[] = {4, 5, 4, 0, 2, 0, reason};
    return send_event(events, down, sizeof down);
  }

  bool command(int events, const Controller& state, unsigned op, const uint8_t* p, unsigned n) {
    auto status = [&](uint8_t error) {
      uint8_t reply[] = {4, 15, 4, error, 1, uint8_t(op), uint8_t(op >> 8)};
      return send_event(events, reply, sizeof reply);
    };
    if (op == 0x041d || op == 0x2016) {
      if (n != 2) return status(0x12);
      if (stage != Connected || p[0] != 2 || p[1]) return status(2);
      if (!status(0)) return false;
      constexpr uint8_t version[] = {4, 12, 8, 0, 2,0, 9, 0xff,0xff, 0,0};
      constexpr uint8_t features[15] = {4, 62, 12, 4, 0, 2,0};
      return op == 0x041d ? send_event(events, version, sizeof version)
                          : send_event(events, features, sizeof features);
    }
    if (op == 0x0406) {
      if (n != 3) return status(0x12);
      if (stage != Connected) return status(2);
      return status(0) && end(events, 0x16);
    }
    if (op == 0x200e) {
      uint8_t reply[] = {4, 14, 4, 1, 14, 32, 0};
      if (n) reply[6] = 0x12;
      else if (stage != Initiating) reply[6] = 0x0c;
      return send_event(events, reply, sizeof reply) && (reply[6] || complete(events, 2));
    }
    if (n < 10 || p[0] > 1 || p[1] > 3 || p[2] > 1 ||
        !p[9] || p[9] > 7 || n != 10u + 16u * __builtin_popcount(p[9])) return status(0x12);
    if (stage != Idle || !state.meta_events || !state.enhanced_complete || (p[0] && !state.listed))
      return status(0x0c);
    if (!status(0)) return false;
    memcpy(peer, p[0] ? state.filter : p + 2, sizeof peer);
    stage = Initiating;
    panel = connect_panel('G', peer);
    if (panel >= 0) deadline = Clock::now() + std::chrono::seconds(15);
    return true;
  }

  bool receive(int events) {
    uint8_t frame[9 + 23] = {2, 2, 0x20, 0, 0, 0, 0, 4, 0};
    ssize_t n = recv(panel, frame + 9, 23, MSG_TRUNC);
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return true;
    if (n <= 0 || n > 23) return end(events, 0x13);
    if (stage == Initiating)
      return n == 1 && frame[9] == 'Y' ? complete(events, 0) : end(events, 0x13);
    frame[3] = n + 4;
    frame[5] = n;
    return send_event(events, frame, n + 9);
  }

  bool acl(int events, const uint8_t* p) {
    if (stage != Connected || p[1] != 2 || (p[2] & 15)) return true;
    constexpr uint8_t credit[] = {4, 19, 5, 1, 2, 0, 1, 0};
    if (!send_event(events, credit, sizeof credit)) return false;
    if ((p[2] != 0 && p[2] != 0x20) || p[3] < 5 || p[3] > 27 ||
        p[5] + 4 != p[3] || p[6]) return end(events, 0x13);
    if (p[7] != 4 || p[8]) return true;
    return send_panel(panel, p + 9, p[5]) == static_cast<ssize_t>(p[5]) || end(events, 0x13);
  }
};

struct Transport { int commands, events; };

void* serve(void* opaque) {
  auto* transport = static_cast<Transport*>(opaque);
  const auto [commands, events] = *transport;
  delete transport;
  Controller state;
  int power = connect_panel('P');
  if (power >= 0) close(power);
  int scan = -1, inquiry = -1, visibility = -1, accessory = -1;
  bool offered = false, waiting = false;
  ClassicPairing classic;
  Central central;
  auto end_offer = [&] {
    if (visibility >= 0) close(std::exchange(visibility, -1));
    waiting = false;
  };
  uint8_t packet[259];
  size_t have = 0;
  while (true) {
    int timeout = -1;
    if (state.inquiry != never) {
      auto now = Clock::now();
      if (now >= state.inquiry) {
        if (inquiry >= 0) close(std::exchange(inquiry, -1));
        constexpr uint8_t complete[] = {4, 1, 1, 0};
        if (state.inquiry_complete && !send_event(events, complete, sizeof complete)) break;
        state.inquiry = never;
        if (waiting && send_panel(visibility, "D", 1) != 1) end_offer();
        waiting = false;
      } else timeout = std::chrono::ceil<std::chrono::milliseconds>(state.inquiry - now).count();
    }
    if (classic.deadline != never) {
      auto now = Clock::now();
      if (now >= classic.deadline) {
        end_offer();
        if (!classic.finish(events)) break;
      } else {
        int left = std::chrono::ceil<std::chrono::milliseconds>(classic.deadline - now).count();
        if (timeout < 0 || left < timeout) timeout = left;
      }
    }
    if (central.deadline != never) {
      auto now = Clock::now();
      if (now >= central.deadline) {
        if (!central.end(events, 0x08)) break;
      } else {
        int left = std::chrono::ceil<std::chrono::milliseconds>(central.deadline - now).count();
        if (timeout < 0 || left < timeout) timeout = left;
      }
    }
    pollfd fds[] = {{commands, POLLIN, 0}, {scan, POLLIN, 0}, {events, 0, 0},
                    {inquiry, POLLIN, 0}, {visibility, POLLIN, 0}, {central.panel, POLLIN, 0}};
    int r = poll(fds, 6, timeout);
    if (r < 0 && errno == EINTR) continue;
    if (r < 0 || fds[2].revents) break;
    if (!fds[0].revents) {
      if (fds[5].revents && !central.receive(events)) break;
      if (fds[4].revents && classic.stage == ClassicPairing::Audio) {
        if (!classic.receive(events, visibility)) break;
        if (classic.stage == ClassicPairing::Idle) end_offer();
      } else if (fds[4].revents) {
        uint8_t record[9 + 248];
        ssize_t n = recv(visibility, record, sizeof record, MSG_TRUNC);
        if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        auto now = Clock::now();
        bool paging = classic.stage == ClassicPairing::Paging && now < classic.deadline;
        if (n == 1 && record[0] == 'S' && wireless_iap && paging && !classic.routing && !classic.serial_peer) {
          classic.serial_peer = true;
        } else if (n == 1 && record[0] == 'B' && paging && !classic.routing && !classic.serial_peer) {
          classic.routing = true;
          classic.deadline = now + std::chrono::seconds(12);
        } else if (n == 1 && record[0] == 'R' && paging && !classic.routing) {
          classic.resume = true;
          if (!classic.connected(events)) break;
        } else if (n == 2 && (record[0] == 'A' || record[0] == 'S') && classic.stage == ClassicPairing::Verify) {
          if (!classic.ready(events, visibility, record[1], record[0] == 'S')) break;
          if (classic.stage == ClassicPairing::Idle) end_offer();
        } else if (n > 0 && !waiting && state.pairing && state.pairing_events &&
            (classic.stage == ClassicPairing::Idle || paging)
            && classic_record(record, n, 9)) {
          if (!classic.start(events, record, n)) break;
          if (classic.stage == ClassicPairing::Idle) end_offer();
        } else {
          end_offer();
          bool approved = !classic.outgoing && n == 1 && record[0] == 'Y';
          if (!classic.finish(events, approved && Clock::now() < classic.deadline)) break;
        }
      }
      if (fds[3].revents) {
        uint8_t record[10 + 248], result[258]{};
        ssize_t n = recv(inquiry, record, sizeof record, MSG_TRUNC);
        if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        if (n <= 0) close(std::exchange(inquiry, -1));
        else if (Clock::now() < state.inquiry) {
          unsigned size = inquiry_result(state.inquiry_mode, record, n, result);
          if (size && send_event(events, result, size)) {
            if (state.remaining && !--state.remaining) state.inquiry = Clock::now();
          } else if (size && errno != EAGAIN) break;
        }
      }
      if (fds[1].revents) {
        uint8_t record[9 + 62], reports[2 * (15 + 31)];
        ssize_t n = recv(scan, record, sizeof record, MSG_TRUNC);
        if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        if (n <= 0) {
          close(scan);
          scan = -1;
        } else {
          unsigned size = advertisement(record, n, reports);
          if (size && !send_event(events, reports, size) && errno != EAGAIN) break;
        }
      }
      continue;
    }
    size_t need = have < 4 ? 4 : 4 + packet[3] + (packet[0] == 2);
    ssize_t n = read(commands, packet + have, need - have);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) break;
    have += n;
    if (packet[0] == 2) {
      if (have < 4) continue;
      if (packet[3] > 251 || (have >= 5 && packet[4])) break;
      if (have < 5u + packet[3]) continue;
      if (classic.stage >= ClassicPairing::Key && packet[1] == 1 && !(packet[2] & 15)) {
        if (!classic.acl(events, visibility, packet)) break;
        if (classic.stage == ClassicPairing::Idle) end_offer();
      } else if (!central.acl(events, packet)) break;
      have = 0;
      continue;
    }
    if (packet[0] != 1) break;
    if (have < 4 || have < 4u + packet[3]) continue;
    uint8_t event[258]{};
    const unsigned op = packet[1] | (packet[2] << 8);
    if (op == 0x0405) {
      uint8_t status[] = {4, 15, 4, 0, 1, 5, 4};
      if (packet[3] != 13) status[3] = 0x12;
      else if (classic.stage != ClassicPairing::Idle || !(state.page_scan & 2) ||
               !state.pairing || !state.pairing_events) status[3] = 0x0c;
      if (!send_event(events, status, sizeof status)) break;
      if (!status[3]) {
        end_offer();
        offered = true;
        if (inquiry >= 0) close(std::exchange(inquiry, -1));
        classic = {};
        classic.outgoing = true;
        memcpy(classic.address, packet + 4, 6);
        classic.stage = ClassicPairing::Paging;
        classic.deadline = Clock::now() + std::chrono::seconds(45);
        visibility = connect_panel('C', classic.address);
        if (visibility < 0 && !classic.finish(events)) break;
      }
      have = 0;
      continue;
    }
    if (op == 0x2043 || op == 0x200e || op == 0x2016 ||
        ((op == 0x0406 || op == 0x041d) && packet[3] >= 2 && packet[4] == 2 && !packet[5])) {
      if (!central.command(events, state, op, packet + 4, packet[3])) break;
      have = 0;
      continue;
    }
    if (op == 0x0c35) {
      have = 0;
      continue;
    }
    if (ClassicPairing::handles(op)) {
      bool pending = classic.stage != ClassicPairing::Idle;
      if (!classic.command(events, visibility, op, packet + 4, packet[3])) break;
      if (pending && classic.stage == ClassicPairing::Idle) end_offer();
      have = 0;
      continue;
    }
    bool active = state.discovering();
    bool searching = state.inquiring();
    unsigned size = state.command(op, packet + 4, packet[3], event);
    bool reset = op == 0x0c03 && !event[6];
    if (reset) {
      central.reset();
      if (accessory >= 0) close(std::exchange(accessory, -1));
    }
    if (!send_event(events, event, size)) break;
    bool left = op == 0x0402 && searching && !state.inquiring() && classic.stage == ClassicPairing::Idle;
    bool audio = classic.stage == ClassicPairing::Audio;
    if (reset || (!audio && (!(state.page_scan & 2) || left))) {
      offered = false;
      end_offer();
      if (reset) classic = {};
      else if (!classic.finish(events)) break;
    } else if (!audio && classic.stage != ClassicPairing::Idle && (!state.pairing || !state.pairing_events)) {
      end_offer();
      if (!classic.finish(events)) break;
    } else if (!audio && !offered && state.inquiring()) {
      offered = true;
      visibility = connect_panel('V');
      waiting = visibility >= 0;
    }
    if (searching != state.inquiring()) {
      if (inquiry >= 0) close(inquiry);
      inquiry = state.inquiring() && classic.stage != ClassicPairing::Paging ? connect_panel('I') : -1;
      if (inquiry >= 0 && wireless_iap) {
        pollfd watch{accessory, POLLIN, 0};
        if (accessory >= 0 && poll(&watch, 1, 0) > 0) close(std::exchange(accessory, -1));
        if (accessory < 0) accessory = connect_panel('J');
      }
    }
    if (active != state.discovering()) {
      if (scan >= 0) close(scan);
      scan = state.discovering() ? connect_panel() : -1;
    }
    have = 0;
  }
  if (scan >= 0) close(scan);
  if (inquiry >= 0) close(inquiry);
  if (accessory >= 0) close(accessory);
  if (visibility >= 0) close(visibility);
  central.reset();
  close(commands);
  close(events);
  return nullptr;
}

}

int open_endpoint(bool commands, int flags) {
  static std::mutex endpoints;
  static int pending = -1;
  std::lock_guard<std::mutex> hold(endpoints);
  if (!commands && pending < 0) { errno = ENXIO; return -1; }
  int fds[2];
  if (pipe2(fds, O_CLOEXEC)) return -1;
  if ((!commands && fcntl(fds[1], F_SETFL, O_NONBLOCK) < 0) ||
      ((flags & O_NONBLOCK) && fcntl(fds[commands ? 1 : 0], F_SETFL, O_NONBLOCK) < 0)) {
    int error = errno;
    close(fds[0]);
    close(fds[1]);
    errno = error;
    return -1;
  }
  if (commands) {
    if (pending >= 0) close(pending);
    pending = fds[0];
    return fds[1];
  }
  auto* transport = new Transport{std::exchange(pending, -1), fds[1]};
  pthread_t t;
  int error = create_host_thread(&t, nullptr, serve, transport);
  if (error) {
    close(transport->commands);
    delete transport;
    close(fds[0]);
    close(fds[1]);
    errno = error;
    return -1;
  }
  pthread_detach(t);
  return fds[0];
}

}
