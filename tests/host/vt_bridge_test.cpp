// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../kernel/vt_bridge.h"
#include <cassert>
#include <cstdio>

int main() {
  idroid::vt::Stream stream;
  idroid::vt::Frame frame{};
  std::vector<uint8_t> packet, annex;
  annex = {0, 0, 0, 1, 0x67, 1, 2, 3, 0, 0, 1, 0x68, 4,
                  0, 0, 0, 1, 0x65, 5, 6, 0, 0, 1, 0x65, 7, 0, 0};
  assert(stream.convert(annex, frame, packet));
  assert(frame.idr && frame.bytes == 13 && frame.sps_len == 4 && frame.pps_len == 2);
  assert(frame.sps[0] == 0x67 && frame.pps[1] == 4);
  assert((packet == std::vector<uint8_t>{0, 0, 0, 3, 0x65, 5, 6, 0, 0, 0, 2, 0x65, 7}));

  annex = {0, 0, 1, 0x41, 0, 0, 3, 1, 2};
  frame = {};
  assert(stream.convert(annex, frame, packet));
  assert(!frame.idr && frame.bytes == 10 && frame.sps_len == 4 && frame.pps_len == 2);
  assert(packet[3] == 6 && packet[7] == 3);
  annex.assign(65536, 0x42);
  annex[0] = annex[1] = annex[2] = 0;
  annex[3] = 1;
  annex[4] = 0x41;
  annex[65529] = 1;
  annex[65530] = annex[65531] = annex[65532] = 0;
  annex[65533] = 1;
  annex[65534] = 0x41;
  assert(stream.convert(annex, frame, packet));
  std::fill(annex.begin(), annex.end(), 0);
  assert(packet.size() == 65536 && packet[2] == 255 && packet[3] == 246);
  assert(packet[65529] == 1 && packet[65533] == 2 && packet.back() == 0x42);
  for (unsigned n = 0; n <= 4; ++n)
    assert(!stream.convert(std::span<const uint8_t>(annex.data(), n), frame, packet));
  annex = {0, 0, 1, 0x41};
  stream.sps.clear();
  assert(!stream.convert(annex, frame, packet));
  annex = {0, 0, 1, 0x67};
  assert(!stream.convert(annex, frame, packet));
  annex = {0, 0, 1, 0x81};
  assert(!stream.convert(annex, frame, packet));
  annex = {0, 0, 1, 0x67};
  annex.resize(sizeof(frame.sps) + 4, 1);
  assert(!stream.convert(annex, frame, packet));
  puts("vt_bridge ok");
}
