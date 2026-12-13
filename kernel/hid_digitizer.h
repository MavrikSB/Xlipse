// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string_view>

namespace digitizer {
struct Contact { bool down; uint16_t x, y; };
struct Screen {
  unsigned count = 0, xmax = 0, ymax = 0;

  constexpr bool decode(std::string_view data, Contact (&out)[2]) const {
    if (!count || count > 2 || data.size() != 6 * count) return false;
    Contact staged[2]{};
    unsigned seen = 0;
    while (!data.empty()) {
      auto byte = [&](int i) { return static_cast<uint8_t>(data[i]); };
      unsigned index = byte(0);
      if (index >= count || (seen & (1u << index)) || byte(1) > 1) return false;
      seen |= 1u << index;
      Contact c{byte(1) != 0, uint16_t(byte(2) | (byte(3) << 8)), uint16_t(byte(4) | (byte(5) << 8))};
      if (c.x > xmax || c.y > ymax) return false;
      staged[index] = c;
      data.remove_prefix(6);
    }
    for (unsigned i = 0; i < count; ++i) out[i] = staged[i];
    return true;
  }
};

constexpr uint64_t sample_time(uint64_t stamp, uint64_t received, uint64_t rate) {
  return stamp && stamp <= received && received - stamp < rate / 4 ? stamp : received;
}

struct Report {
  uint64_t timestamp;
  bool down;
  Screen screen{};
  Contact contacts[2]{};
  bool cancel = false;

  constexpr unsigned active() const {
    return unsigned(contacts[0].down) | (unsigned(contacts[1].down) << 1);
  }

  constexpr bool same_contacts(const Report& r) const {
    return !cancel && !r.cancel && screen.count && screen.count == r.screen.count &&
           screen.xmax == r.screen.xmax && screen.ymax == r.screen.ymax && active() == r.active();
  }
};

struct ReportQueue {
  static constexpr unsigned capacity = 32;
  unsigned head, count;
  Report pending[capacity];

  constexpr bool push(const Report& r, bool has_screen) {
    auto back = [&](unsigned n) -> Report& { return pending[(head + count - n) % capacity]; };
    if (count >= 3 && r.active() && r.same_contacts(back(1)) &&
        r.same_contacts(back(2)) && r.same_contacts(back(3))) {
      bool reverse = false;
      for (unsigned i = 0; i < r.screen.count; ++i) {
        if (!r.contacts[i].down) continue;
        const auto& a = back(2).contacts[i];
        const auto& b = back(1).contacts[i];
        const auto& c = r.contacts[i];
        if (int64_t(b.x - a.x) * (c.x - b.x) + int64_t(b.y - a.y) * (c.y - b.y) < 0) reverse = true;
      }
      if (!reverse) {
        back(1) = r;
        return true;
      }
    }
    const unsigned reserved = !has_screen || r.cancel ? 0 : r.screen.count && !r.active() ? 1 : 2;
    if (count >= capacity - reserved) return false;
    pending[(head + count) % capacity] = r;
    ++count;
    return true;
  }

  constexpr bool pop(Report& r) {
    if (!count) return false;
    r = pending[head];
    head = (head + 1) % capacity;
    --count;
    return true;
  }
};

constexpr Screen parse(std::string_view items) {
  Screen s;
  unsigned depth = 0, page = 0, usage = 0, bits = 0, count = 0, maximum = 0, field = 0;
  while (!items.empty()) {
    unsigned tag = uint8_t(items.front());
    unsigned n = tag & 3;
    if (n == 3) n = 4;
    if (items.size() <= n) return {};
    unsigned value = 0;
    for (unsigned i = 0; i < n; ++i) value |= unsigned(uint8_t(items[1 + i])) << (8 * i);
    items.remove_prefix(n + 1);
    switch (tag & 0xfc) {
      case 0x04: page = value; break;
      case 0x08:
        if (usage || value > 65535 || page > 65535) return {};
        usage = page * 65536 + value;
        break;
      case 0x14: if (value) return {}; break;
      case 0x24: maximum = value; break;
      case 0x74: bits = value; break;
      case 0x94: count = value; break;
      case 0xa0:
        if (!depth) {
          if (usage != 0xd0004 || value != 1) return {};
        } else if (depth != 1 || usage != 0xd0022 || value != 2 || s.count >= 2) return {};
        ++depth;
        usage = field = 0;
        break;
      case 0xc0:
        if (n || usage || !depth) return {};
        if (--depth == 0) return items.empty() && s.count ? s : Screen{};
        if (field != 5) return {};
        ++s.count;
        break;
      case 0x80: {
        if (depth != 2 || field >= 5) return {};
        constexpr unsigned usages[] = {0xd0038, 0xd0033, 0, 0x10030, 0x10031};
        constexpr unsigned widths[] = {8, 1, 1, 16, 16};
        if (usage != usages[field] || bits != widths[field] ||
            count != (field == 2 ? 7u : 1u) || value != (field == 2 ? 3u : 2u)) return {};
        if (field == 1 && maximum != 1) return {};
        if (field >= 3) {
          unsigned& limit = field == 3 ? s.xmax : s.ymax;
          if (!maximum || maximum > 65535 || (s.count && limit != maximum)) return {};
          limit = maximum;
        }
        usage = 0;
        ++field;
        break;
      }
      default: return {};
    }
  }
  return {};
}
}
