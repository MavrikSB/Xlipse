// SPDX-License-Identifier: GPL-3.0-or-later

#include "../../kernel/hid_digitizer.h"

using namespace std::literals;
#define START "\x05\x0d\x09\x04\xa1\x01"
#define FINGER \
    "\x05\x0d\x09\x22\xa1\x02\x09\x38\x95\x01\x75\x08\x81\x02" \
    "\x15\x00\x25\x01\x09\x33\x75\x01\x81\x02\x95\x07\x81\x03" \
    "\x05\x01\x26\x20\x03\x09\x30\x75\x10\x95\x01\x81\x02\x26\xe0\x01\x09\x31\x81\x02\xc0"

constexpr auto s = digitizer::parse(START FINGER FINGER "\xc0"sv);
static_assert(s.count == 2 && s.xmax == 800 && s.ymax == 480);
static_assert(!digitizer::parse(START FINGER FINGER FINGER "\xc0"sv).count);
static_assert(!digitizer::parse(START FINGER ""sv).count);
static_assert(!digitizer::parse(START "\x85\x01" FINGER "\xc0"sv).count);

constexpr bool check() {
  digitizer::Contact c[2]{};
  return s.decode("\1\0\0\0\0\0\0\1\x20\3\xe0\1"sv, c) &&
         c[0].down && c[0].x == 800 && c[0].y == 480 && !c[1].down &&
         !s.decode("\0\0\0\0\0\0\0\1\x20\3\xe0\1"sv, c) &&
         !s.decode("\1\0\0\0\0\0\0\1\x21\3\xe0\1"sv, c) &&
         !s.decode("\1\0\0\0\0\0\0\1\x20\3\xe0"sv, c) && c[0].down && c[0].x == 800;
}
static_assert(check());

constexpr uint64_t hz = 24000000;
static_assert(digitizer::sample_time(hz - hz / 60, hz, hz) == hz - hz / 60);
static_assert(digitizer::sample_time(0, hz, hz) == hz);
static_assert(digitizer::sample_time(hz + 1, hz, hz) == hz);
static_assert(digitizer::sample_time(hz - hz / 4, hz, hz) == hz);

constexpr digitizer::Report move(uint16_t x) {
  return {hz + x * 24000u, false, s, {{true, x, 80}, {}}};
}

constexpr bool backlog() {
  digitizer::ReportQueue q{};
  digitizer::Report r{};
  for (unsigned round = 0; round < 11; ++round) {
    for (unsigned x = 0; x <= 120; ++x)
      if (!q.push(move(x), true)) return false;
    if (!q.push({hz + 121 * 24000u, false, s}, true) || q.count != 4) return false;
    if (!q.pop(r) || !r.contacts[0].down || r.contacts[0].x != 0 || r.timestamp != hz) return false;
    if (!q.pop(r) || r.contacts[0].x != 1) return false;
    if (!q.pop(r) || r.contacts[0].x != 120 || r.timestamp != hz + 120 * 24000u) return false;
    if (!q.pop(r) || r.contacts[0].down || q.pop(r)) return false;
  }
  return true;
}
static_assert(backlog());

constexpr bool boundaries() {
  digitizer::ReportQueue q{};
  digitizer::Report r{};
  if (!q.push(move(20), true) || !q.push(move(40), true) || !q.push(move(60), true) ||
      !q.push(move(10), true)) return false;
  auto two = move(5);
  two.contacts[1] = {true, 9, 10};
  if (!q.push(two, true) || !q.push(move(4), true) || !q.push({hz, true}, true) ||
      !q.push(move(2), true) || q.count != 8) return false;
  if (!q.pop(r) || !q.pop(r) || !q.pop(r) || r.contacts[0].x != 60) return false;
  if (!q.pop(r) || r.contacts[0].x != 10 || !q.pop(r) || !r.contacts[1].down) return false;
  if (!q.pop(r) || r.contacts[1].down || !q.pop(r) || r.screen.count || !r.down) return false;
  return q.pop(r) && r.contacts[0].x == 2 && !q.count;
}
static_assert(boundaries());

constexpr bool full() {
  digitizer::ReportQueue q{};
  for (unsigned i = 0; i < q.capacity - 2; ++i) {
    auto r = move(i);
    r.contacts[1].down = (i & 1) != 0;
    if (!q.push(r, true)) return false;
  }
  return !q.push(move(50), true) && q.push({hz, false, s}, true) &&
         q.push({hz, false, s, {}, true}, true) && !q.push({hz, false, s, {}, true}, true);
}
static_assert(full());
