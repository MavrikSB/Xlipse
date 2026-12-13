// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <cstring>

#include "darwin.h"
#include "wlan_state.h"

namespace idroid::trap::wifi {
constexpr bool wireless_cmd(uint32_t cmd) {
  return cmd == 0xc02869c9 || cmd == 0x802869c8 || cmd == 0xc03069c9 || cmd == 0x803069c8;
}

struct Query {
  uint32_t selector, value, length, reserved;
  uint64_t buffer;
};
static_assert(sizeof(Query) == 24);

struct Reply {
  uint32_t scalar = 0;
  uint32_t length = 0;
  uint8_t payload[2280]{};

  int bytes(const void* data, uint32_t n, uint32_t capacity) {
    if (capacity < n || n > sizeof payload) return darwin::ERANGE_;
    memcpy(payload, data, n);
    length = n;
    return 0;
  }
};

struct Channel {
  uint32_t version = 1;
  uint32_t number = 0;
  uint32_t flags = 0;
};

constexpr Channel channel(int mhz) {
  if (mhz == 2484) return {1, 14, 8};
  if (mhz >= 2412 && mhz <= 2472 && (mhz - 2407) % 5 == 0)
    return {1, static_cast<uint32_t>((mhz - 2407) / 5), 8};
  if (mhz >= 5005 && mhz <= 5895 && mhz % 5 == 0) return {1, static_cast<uint32_t>((mhz - 5000) / 5), 16};
  return {};
}

constexpr size_t kMaxScan = 32;
struct ScanEntry {
  Channel ch;
  int32_t rssi;
  uint32_t security;
};

inline bool decode_scan(const uint8_t* p, ScanEntry& row) {
  if (memcmp(p, "WIF1", 4) || p[4] > 1 || !p[5] || p[5] > 32 || (p[38] & 1)) return false;
  constexpr uint8_t absent[6]{}, masked[6]{2};
  if (!memcmp(p + 38, absent, 6) || !memcmp(p + 38, masked, 6)) return false;
  auto word = [&](unsigned offset) {
    uint32_t v;
    memcpy(&v, p + offset, sizeof v);
    return ntohl(v);
  };
  row = {channel(static_cast<int32_t>(word(44))), static_cast<int32_t>(word(48)), word(60)};
  return row.ch.number && row.rssi > -127 && row.rssi < 0 && row.security <= 3;
}

inline int set(const Query& request, bool trusted, const unsigned char* scan = nullptr, size_t count = 0,
               unsigned* cursor = nullptr) {
  namespace d = idroid::darwin;
  if (request.selector != 10 && request.selector != 86) return d::ENOTSUP_;
  if (!trusted) return d::EACCES_;
  if (!cursor || count > kMaxScan || (count && !scan)) return d::EINVAL_;
  ScanEntry row;
  for (size_t i = 0; i < count; ++i) {
    if (decode_scan(scan + i * 64, row)) {
      *cursor = 0;
      return 0;
    }
  }
  return d::EAGAIN_;
}

inline int query(const Query& request, const WlanState& link, bool trusted, Reply& out,
                 const unsigned char* scan = nullptr, size_t count = 0, unsigned* cursor = nullptr,
                 const uint8_t* rsn = nullptr) {
  namespace d = idroid::darwin;
  const uint32_t n = request.length;
  switch (request.selector) {
    case 1: {
      if (!trusted) return d::EACCES_;
      if (!link.connected || !link.ssid_len || link.ssid_len > 32) return d::ENOENT_;
      if (n == 40) {
        struct {
          uint32_t version, length;
          uint8_t name[32];
        } ssid{1, link.ssid_len, {}};
        memcpy(ssid.name, link.ssid, link.ssid_len);
        return out.bytes(&ssid, sizeof ssid, n);
      }
      return out.bytes(link.ssid, link.ssid_len, n);
    }
    case 4: {
      auto ch = channel(link.frequency);
      if (!link.connected || !ch.number) return d::ENOENT_;
      if (n == sizeof ch) return out.bytes(&ch, sizeof ch, n);
      struct {
        uint32_t version;
        Channel channel;
      } data{1, ch};
      return out.bytes(&data, sizeof data, n);
    }
    case 9: {
      if (!trusted) return d::EACCES_;
      constexpr uint8_t absent[6]{}, masked[6]{2};
      if (!link.connected || (link.bssid[0] & 1) || !memcmp(link.bssid, absent, 6) ||
          !memcmp(link.bssid, masked, 6))
        return d::ENOENT_;
      if (n == 12) {
        struct {
          uint32_t version;
          uint8_t mac[6], pad[2];
        } data{1, {}, {}};
        memcpy(data.mac, link.bssid, 6);
        return out.bytes(&data, sizeof data, n);
      }
      return out.bytes(link.bssid, 6, n);
    }
    case 390:
    case 11:
    case 103: {
      if (!trusted) return d::EACCES_;
      const bool current = request.selector == 103;
      if ((!current && !cursor) || count > kMaxScan || (count && !scan)) return d::EINVAL_;
      if (current && (!link.connected || !link.ssid_len || link.ssid_len > 32)) return d::ENOENT_;
      for (unsigned i = current ? 0 : *cursor; i < count; ++i) {
        const auto* p = scan + 64 * i;
        ScanEntry row;
        if (!decode_scan(p, row)) continue;
        if (current) {
          if (p[5] != link.ssid_len || memcmp(link.ssid, p + 6, p[5]) || memcmp(link.bssid, p + 38, 6))
            continue;
          if (link.frequency) row.ch = channel(link.frequency);
          if (!row.ch.number) return d::ENOENT_;
          if (link.rssi > -127 && link.rssi < 0) row.rssi = link.rssi;
        }
        if (n < 140) return d::ERANGE_;
        const uint32_t version = 1;
        const int16_t signal = static_cast<int16_t>(row.rssi);
        const uint16_t capabilities = row.security ? 0x11 : 1;
        out.length = n >= sizeof out.payload ? sizeof out.payload : n >= 1164 ? 1164 : 140;
        memset(out.payload, 0, out.length);
        memcpy(out.payload, &version, 4);
        memcpy(out.payload + 4, &row.ch, 12);
        memcpy(out.payload + 22, &signal, 2);
        memcpy(out.payload + 26, &capabilities, 2);
        memcpy(out.payload + 28, p + 38, 6);
        memcpy(out.payload + 96, p + 5, 1 + p[5]);
        if (rsn && out.length >= 204) {
          const uint8_t* ie = rsn + 64 * i;
          if (ie[0] == 48 && ie[1] >= 2 && ie[1] <= 62) {
            uint16_t size = 2 + ie[1];
            memcpy(out.payload + 138, &size, 2);
            memcpy(out.payload + 140, ie, size);
          }
        }
        if (!current) *cursor = i + 1;
        return 0;
      }
      return current ? d::ENOENT_ : d::EIO_;
    }
    case 12: {
      if (!n) return d::EINVAL_;
      constexpr uint8_t optional[23]{};
      return out.bytes(optional, n < sizeof optional ? n : sizeof optional, n);
    }
    case 13:
    case 15: {
      uint32_t value = request.selector == 15 ? 1u : (link.connected ? 4u : 0u);
      if (!n) {
        out.scalar = value;
        return 0;
      }
      if (n == sizeof value) return out.bytes(&value, sizeof value, n);
      uint32_t data[] = {1, value};
      return out.bytes(data, sizeof data, n);
    }
    case 16: {
      if (!link.connected || link.rssi <= -127 || link.rssi >= 0) return d::ENOENT_;
      if (n == 4) return out.bytes(&link.rssi, 4, n);
      int32_t data[13] = {1, 1, 0, link.rssi, 0, 0, 0, link.rssi};
      return out.bytes(data, sizeof data, n);
    }
    case 19: {
      if (!link.connected && !link.power) return d::EAGAIN_;
      uint32_t data[6] = {1, 1, link.power == 2 ? 0u : 1u};
      return out.bytes(data, sizeof data, n);
    }
    case 51: {
      for (int i = 0; i < 2; ++i)
        if (link.country[i] < 'A' || link.country[i] > 'Z') return d::ENOENT_;
      return out.bytes(link.country, 3, n);
    }
    case 27:
    case 254: {
      struct {
        uint32_t version, used;
        Channel entries[kMaxScan + 1];
      } data{1, 0, {}};
      auto add = [&](Channel ch) {
        if (!ch.number) return;
        ch.flags |= 2;
        for (unsigned i = 0; i < data.used; ++i)
          if (data.entries[i].number == ch.number && data.entries[i].flags == ch.flags) return;
        data.entries[data.used++] = ch;
      };
      if (link.connected) add(channel(link.frequency));
      if (trusted && scan && count <= kMaxScan) {
        ScanEntry row;
        for (size_t i = 0; i < count; ++i)
          if (decode_scan(scan + 64 * i, row)) add(row.ch);
      }
      if (!data.used) return d::ENOENT_;
      return out.bytes(&data, 8 + sizeof(Channel) * data.used, n);
    }
    case 96:
    case 97:
      return d::ENOENT_;
    default:
      return d::ENOTSUP_;
  }
}
}
