// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../kernel/wifi_ioctl.h"

#include <cassert>
#include <cstdio>

using namespace idroid::trap;
namespace d = idroid::darwin;

static_assert(wifi::wireless_cmd(0xc02869c9) && wifi::wireless_cmd(0x803069c8));
static_assert(!wifi::wireless_cmd(0x802069c8) && !wifi::wireless_cmd(0xc020699f));
static_assert(wifi::channel(2412).number == 1 && wifi::channel(2484).number == 14);
static_assert(wifi::channel(5180).number == 36 && wifi::channel(5825).number == 165);
static_assert(!wifi::channel(5955).number && !wifi::channel(2413).number && !wifi::channel(0).number);

int main() {
  WlanState state{};
  wifi::Reply reply;
  auto get = [&](uint32_t selector, uint32_t n, bool trusted = true) {
    reply = {};
    return wifi::query({selector, 0, n, 0, 0}, state, trusted, reply);
  };
  auto field = [&](int n) {
    int32_t value;
    memcpy(&value, reply.payload + n * 4, sizeof value);
    return value;
  };
  assert(get(51, 3) == d::ENOENT_);
  memcpy(state.country, "US", 3);
  assert(!get(51, 3) && reply.length == 3 && !memcmp(reply.payload, "US", 3));
  assert(get(51, 2) == d::ERANGE_);
  assert(!get(13, 0) && !reply.scalar);
  assert(get(19, 24) == d::EAGAIN_);
  state.power = 2;
  assert(!get(19, 24) && field(2) == 0);
  state.power = 1;
  assert(!get(19, 24) && field(2) == 1);
  state.power = 0;
  assert(get(1, 32) == d::ENOENT_);
  assert(get(9, 6) == d::ENOENT_);
  assert(get(16, 52) == d::ENOENT_);
  assert(get(96, 0) == d::ENOENT_ && get(97, 16) == d::ENOENT_);
  assert(get(103, 2280) == d::ENOENT_);
  assert(get(103, 2280, false) == d::EACCES_);
  assert(get(999, 0) == d::ENOTSUP_);
  assert(get(12, 0) == d::EINVAL_);
  assert(!get(12, 23) && reply.length == 23);
  for (unsigned i = 0; i < reply.length; ++i) assert(reply.payload[i] == 0);
  assert(!get(12, 14) && reply.length == 14);
  assert(!get(12, 4096) && reply.length == 23);
  state.connected = true;
  assert(!get(19, 24) && field(0) == 1 && field(1) == 1 && field(2) == 1);
  assert(!get(13, 0) && reply.scalar == 4);
  assert(!get(15, 8) && field(0) == 1 && field(1) == 1);
  state.bssid[0] = 2;
  assert(get(9, 6) == d::ENOENT_);
  state.bssid[5] = 7;
  assert(get(9, 6, false) == d::EACCES_);
  assert(!get(9, 6) && reply.length == 6 && !memcmp(reply.payload, state.bssid, 6));
  state.ssid_len = 4;
  memcpy(state.ssid, "a\0bc", 4);
  assert(get(1, 32, false) == d::EACCES_);
  assert(get(1, 3) == d::ERANGE_ && !reply.length);
  assert(!get(1, 32) && reply.length == 4 && !memcmp(reply.payload, state.ssid, 4));
  assert(!get(1, 40) && field(1) == 4 && !memcmp(reply.payload + 8, state.ssid, 4));
  state.ssid_len = 33;
  assert(get(1, 40) == d::ENOENT_);
  state.rssi = -127;
  assert(get(16, 52) == d::ENOENT_);
  state.rssi = -56;
  assert(!get(16, 52) && field(1) == 1 && field(3) == -56 && field(7) == -56);
  state.frequency = 5180;
  assert(!get(4, 16) && field(2) == 36 && field(3) == 16);
  assert(!get(254, 4824) && reply.length == 20 && field(0) == 1 && field(1) == 1 && field(2) == 1 &&
         field(3) == 36 && field(4) == 18);
  assert(get(254, 19) == d::ERANGE_ && !reply.length);
  state.frequency = 2412;
  assert(!get(27, 20) && field(3) == 1 && field(4) == 10);
  state.connected = false;
  assert(get(254, 4824) == d::ENOENT_);
  uint8_t scan[3 * 64]{};
  auto frame = [&](unsigned index, uint32_t security) {
    auto p = scan + 64 * index;
    memcpy(p, "WIF1", 4);
    p[5] = 32;
    memset(p + 6, 'A' + index, 32);
    p[38] = 2;
    p[43] = 1 + index;
    uint32_t words[] = {htonl(5180), htonl(-53), 0, 0, htonl(security)};
    memcpy(p + 44, words, sizeof words);
  };
  unsigned cursor = 7;
  auto start = [&](unsigned op, bool trusted = true) {
    return wifi::set({op, 0, 0, 0, 0}, trusted, scan, 3, &cursor);
  };
  auto next = [&](unsigned size, bool trusted = true) {
    reply = {};
    return wifi::query({11, 0, size, 0, 0}, state, trusted, reply, scan, 3, &cursor);
  };
  assert(start(10) == d::EAGAIN_ && cursor == 7);
  frame(0, 4);
  frame(1, 2);
  frame(2, 0);
  wifi::Query channels{27, 0, 4824, 0, 0};
  assert(wifi::query(channels, state, false, reply, scan, 3) == d::ENOENT_);
  assert(!wifi::query(channels, state, true, reply, scan, 3));
  assert(field(1) == 1 && field(3) == 36 && field(4) == 18);
  state.connected = true;
  assert(!wifi::query(channels, state, true, reply, scan, 3));
  assert(reply.length == 32 && field(1) == 2 && field(3) == 1 && field(6) == 36);
  wifi::Query current{103, 0, 2280, 0, 0};
  state.ssid_len = 32;
  memcpy(state.ssid, scan + 64 + 6, 32);
  memcpy(state.bssid, scan + 64 + 38, 6);
  assert(wifi::query(current, state, false, reply, scan, 3) == d::EACCES_);
  assert(!wifi::query(current, state, true, reply, scan, 3));
  assert(reply.length == 2280 && field(2) == 1 && reply.payload[26] == 17);
  assert(!memcmp(reply.payload + 28, state.bssid, 6) && !memcmp(reply.payload + 97, state.ssid, 32));
  for (unsigned i = 129; i < reply.length; ++i) assert(reply.payload[i] == 0);
  assert(!wifi::query(current, state, true, reply, scan, 3, &cursor) && cursor == 7);
  state.bssid[5] ^= 1;
  assert(wifi::query(current, state, true, reply, scan, 3) == d::ENOENT_);
  state.bssid[5] ^= 1;
  state.ssid[31] ^= 1;
  assert(wifi::query(current, state, true, reply, scan, 3) == d::ENOENT_);
  state.ssid[31] ^= 1;
  state.connected = false;
  assert(wifi::query(current, state, true, reply, scan, 3) == d::ENOENT_);
  assert(start(86, false) == d::EACCES_ && cursor == 7);
  assert(start(42) == d::ENOTSUP_);
  assert(!start(86) && cursor == 0);
  assert(next(1164, false) == d::EACCES_ && cursor == 0);
  assert(next(139) == d::ERANGE_ && cursor == 0);
  assert(!next(1164) && cursor == 2 && reply.length == 1164);
  assert(field(0) == 1 && field(2) == 36 && reply.payload[26] == 17);
  assert(!memcmp(reply.payload + 28, scan + 64 + 38, 6));
  assert(!memcmp(reply.payload + 96, scan + 64 + 5, 33));
  assert(!next(140) && reply.length == 140 && cursor == 3 && reply.payload[26] == 1);
  assert(next(1164) == d::EIO_ && !reply.length);
  assert(!start(10) && cursor == 0);
  uint8_t ies[3 * 64]{};
  ies[64] = 48;
  ies[65] = 2;
  ies[66] = 1;
  wifi::Query cache{390, 0, 2280, 0, 0};
  assert(wifi::query(cache, state, false, reply, scan, 3, &cursor, ies) == d::EACCES_);
  assert(!wifi::query(cache, state, true, reply, scan, 3, &cursor, ies));
  assert(cursor == 2 && reply.payload[138] == 4 && !memcmp(reply.payload + 140, ies + 64, 4));
  cursor = 0;
  ies[65] = 63;
  assert(!wifi::query(cache, state, true, reply, scan, 3, &cursor, ies));
  assert(reply.payload[138] == 0 && reply.payload[140] == 0);
  cursor = 0;
  assert(wifi::set({10, 0, 0, 0, 0}, true, scan, 33, &cursor) == d::EINVAL_);
  assert(wifi::query({11, 0, 140, 0, 0}, state, true, reply, nullptr, 1, &cursor) == d::EINVAL_);
  scan[64 + 5] = 33;
  scan[128 + 38] = 1;
  assert(next(1164) == d::EIO_);
  assert(get(4, 16) == d::ENOENT_ && get(16, 52) == d::ENOENT_ && get(9, 6) == d::ENOENT_);
  puts("Wi-Fi ioctl replies passed");
}
