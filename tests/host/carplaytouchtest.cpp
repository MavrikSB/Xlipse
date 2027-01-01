// SPDX-License-Identifier: GPL-3.0-or-later
#include <cassert>
#include <cstdio>
#include <string>

#include "../../kernel/carplay_touch.h"

using namespace idroid::carplay;

int main() {
  std::string uuid = "12345678-9abC-4000-8000-0123456789ab";
  constexpr auto producer = "/usr/libexec/airplayd";
  assert(accepts_display(producer, "AirPlay", true, uuid));
  assert(!accepts_display("/private/tmp/airplayd", "AirPlay", true, uuid));
  assert(!accepts_display(producer, "USB", true, uuid));
  assert(!accepts_display(producer, "AirPlay", false, uuid));
  assert(!accepts_display(producer, "AirPlay", true, "00000000-0000-0000-0000-000000000000"));
  assert(!accepts_display(producer, "AirPlay", true, uuid + '0'));
  assert(!accepts_display(producer, "AirPlay", true, uuid.substr(1)));
  uuid[8] = 'a';
  assert(!accepts_display(producer, "AirPlay", true, uuid));
  uuid[8] = '-';
  uuid[9] = '\0';
  assert(!accepts_display(producer, "AirPlay", true, uuid));

  TouchQueue queue{};
  TouchFrame frame{};
  assert(!queue.push(0, frame));
  int first = queue.attach(11);
  for (unsigned round = 0; round < 2; ++round) {
    for (unsigned i = 0; i < TouchQueue::capacity + 8; ++i)
      assert(queue.push(first, {{{true, 0.5f, 0.5f}, {true, 0.25f, 0.25f}}, i}));
    assert(queue.push(first, {}));
    for (unsigned i = 0; i + 1 < TouchQueue::capacity; ++i) {
      assert(queue.pop(frame) && frame.finger[0].down && frame.finger[1].down);
      assert(frame.time_ns == i);
    }
    assert(queue.pop(frame) && !frame.finger[0].down && !frame.finger[1].down);
    assert(!queue.pop(frame));
    assert(queue.push(first, {}) && queue.pop(frame));
  }
  assert(queue.push(first, {}));
  int second = queue.attach(12);
  int wakes = 0;
  auto wake = [&] { ++wakes; };
  assert(first != second && !queue.pop(frame));
  assert(!queue.push(first, {}) && !queue.detach(first, wake));
  assert(!queue.release_process(11, wake) && wakes == 0);
  assert(queue.push(second, {}) && queue.pop(frame));
  assert(queue.push(second, {}) && queue.detach(second, wake));
  assert(!queue.release_process(12, wake) && wakes == 1);
  assert(!queue.pop(frame) && !queue.push(second, {}));

  static constexpr uint8_t bytes[] = {
      0x05, 0x0d, 0x09, 0x04, 0xa1, 0x01, 0x05, 0x0d, 0x09, 0x22, 0xa1, 0x02,
      0x09, 0x38, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02, 0x15, 0x00, 0x25, 0x01,
      0x09, 0x33, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02, 0x95, 0x07, 0x81, 0x03,
      0x05, 0x01, 0x26, 0x80, 0x07, 0x09, 0x30, 0x75, 0x10, 0x95, 0x01, 0x81,
      0x02, 0x26, 0x38, 0x04, 0x09, 0x31, 0x81, 0x02, 0xc0, 0x05, 0x0d, 0x09,
      0x22, 0xa1, 0x02, 0x09, 0x38, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02, 0x15,
      0x00, 0x25, 0x01, 0x09, 0x33, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02, 0x95,
      0x07, 0x81, 0x03, 0x05, 0x01, 0x26, 0x80, 0x07, 0x09, 0x30, 0x75, 0x10,
      0x95, 0x01, 0x81, 0x02, 0x26, 0x38, 0x04, 0x09, 0x31, 0x81, 0x02, 0xc0,
      0xc0,
  };
  static_assert(sizeof bytes == 109);
  std::string descriptor(reinterpret_cast<const char*>(bytes), sizeof bytes);
  TouchLayout layout;
  assert(parse_descriptor(descriptor, &layout));
  assert(layout.width == 1920 && layout.height == 1080);
  assert(!parse_descriptor(descriptor, nullptr));
  assert(!parse_descriptor(descriptor + 'x', &layout));
  for (size_t i = 0; i < descriptor.size(); ++i) {
    assert(!parse_descriptor(std::string_view(descriptor).substr(0, i), &layout));
    descriptor[i] ^= 1;
    assert(!parse_descriptor(descriptor, &layout));
    descriptor[i] ^= 1;
  }
  assert(layout.width == 1920 && layout.height == 1080);
  Contact contacts[2]{};
  std::string report("\x00\x01\xa5\x06\xb2\x01\x01\x00\x00\x00\x00\x00", 12);
  assert(decode_report(layout, report, contacts));
  assert(contacts[0].down && contacts[0].x == 1701.f / 1920 && contacts[0].y == 434.f / 1080);
  assert(!contacts[1].down);
  report.assign("\x00\x01\xc0\x03\x1c\x02\x01\x01\x80\x07\x38\x04", 12);
  assert(decode_report(layout, report, contacts));
  assert(contacts[0].down && contacts[0].x == .5f && contacts[0].y == .5f);
  assert(contacts[1].down && contacts[1].x == 1 && contacts[1].y == 1);
  report[1] = 0;
  assert(!decode_report({}, report, contacts));
  assert(!decode_report(layout, report + 'x', contacts));
  for (size_t i = 0; i < report.size(); ++i)
    assert(!decode_report(layout, std::string_view(report).substr(0, i), contacts));
  for (int i : {0, 6, 7, 8, 10}) {
    std::string bad = report;
    ++bad[i];
    assert(!decode_report(layout, bad, contacts));
    assert(contacts[0].down && contacts[1].down);
  }
  assert(decode_report(layout, report, contacts) && !contacts[0].down && contacts[1].down);
  for (int i : {39, 90}) {
    descriptor[i] = 0;
    descriptor[i + 1] = 5;
  }
  assert(parse_descriptor(descriptor, &layout) && layout.width == 1280);
  descriptor[40] = descriptor[91] = 0;
  assert(!parse_descriptor(descriptor, &layout));

  assert(accepts_button_device(producer, "AirPlay", true));
  assert(!accepts_button_device("/usr/bin/other", "AirPlay", true));
  assert(!accepts_button_device(producer, "USB", true));
  assert(!accepts_button_device(producer, "AirPlay", false));

  ButtonLayout blayout{};
  assert(!parse_button_descriptor(std::string(reinterpret_cast<const char*>(bytes), sizeof bytes), &blayout));

  static constexpr uint8_t wheel_desc[] = {
      0x05, 0x0c,
      0x09, 0x01,
      0xa1, 0x01,
      0x85, 0x01,
      0x15, 0x00, 0x25, 0x01,
      0x75, 0x01, 0x95, 0x06,
      0x09, 0xcd,
      0x09, 0xb5,
      0x09, 0xb6,
      0x09, 0xcf,
      0x0a, 0x23, 0x02,
      0x0a, 0x24, 0x02,
      0x81, 0x02,
      0x75, 0x02, 0x95, 0x01,
      0x81, 0x03,
      0xc0,
      0x05, 0x0b,
      0x09, 0x01,
      0xa1, 0x01,
      0x85, 0x02,
      0x75, 0x01, 0x95, 0x03,
      0x09, 0x20,
      0x09, 0x26,
      0x09, 0x2f,
      0x81, 0x02,
      0x75, 0x05, 0x95, 0x01,
      0x81, 0x03,
      0xc0,
      0x05, 0x01,
      0x09, 0x08,
      0xa1, 0x01,
      0x85, 0x03,
      0x75, 0x01, 0x95, 0x05,
      0x09, 0x8d,
      0x09, 0x90,
      0x09, 0x91,
      0x09, 0x8f,
      0x09, 0x8e,
      0x81, 0x02,
      0x75, 0x03, 0x95, 0x01,
      0x81, 0x03,
      0x15, 0x81, 0x25, 0x7f,
      0x75, 0x08, 0x95, 0x01,
      0x09, 0x37,
      0x81, 0x06,
      0xc0,
  };
  assert(parse_button_descriptor(
      std::string_view(reinterpret_cast<const char*>(wheel_desc), sizeof wheel_desc), &blayout));
  assert(blayout.uses_report_ids && blayout.field_count == 15 && blayout.report_count == 3);
  assert(blayout.expected_bytes(1) == 2 && blayout.expected_bytes(2) == 2 && blayout.expected_bytes(3) == 3);

  ButtonState bstate{};
  KeyEdge edges[32]{};
  size_t edge_count = 0;

  assert(decode_button_report(blayout, bstate, std::string_view("\x01\x18", 2), edges, edge_count));
  assert(edge_count == 2 && edges[0].page == 0x0c && edges[0].usage == 0xcf && edges[0].down);
  assert(edges[1].page == 0x0c && edges[1].usage == 0x223 && edges[1].down);
  assert(decode_button_report(blayout, bstate, std::string_view("\x01\x18", 2), edges, edge_count));
  assert(edge_count == 0);
  assert(decode_button_report(blayout, bstate, std::string_view("\x01\x10", 2), edges, edge_count));
  assert(edge_count == 1 && edges[0].page == 0x0c && edges[0].usage == 0xcf && !edges[0].down);

  assert(decode_button_report(blayout, bstate, std::string_view("\x02\x01", 2), edges, edge_count));
  assert(edge_count == 1 && edges[0].page == 0x0b && edges[0].usage == 0x20 && edges[0].down);

  assert(decode_button_report(blayout, bstate, std::string_view("\x03\x00\x02", 3), edges, edge_count));
  assert(edge_count == 4 && edges[0].page == 0x01 && edges[0].usage == 0x8e && edges[0].down && !edges[1].down);
  assert(decode_button_report(blayout, bstate, std::string_view("\x03\x00\xff", 3), edges, edge_count));
  assert(edge_count == 2 && edges[0].page == 0x01 && edges[0].usage == 0x8f && edges[0].down && !edges[1].down);

  assert(!decode_button_report(blayout, bstate, std::string_view("\x01", 1), edges, edge_count));
  assert(!decode_button_report(blayout, bstate, std::string_view("\x09\x00", 2), edges, edge_count));

  release_all_buttons(blayout, bstate, edges, edge_count);
  assert(edge_count == 2 && bstate.pressed_mask == 0);
  assert(edges[0].page == 0x0c && edges[0].usage == 0x223 && !edges[0].down);
  assert(edges[1].page == 0x0b && edges[1].usage == 0x20 && !edges[1].down);

  static constexpr uint8_t oem_single_touch[] = {
      0x05, 0x0d,
      0x09, 0x04,
      0xa1, 0x01,
      0x85, 0x01,
      0x09, 0x22,
      0xa1, 0x02,
      0x09, 0x42,
      0x09, 0x32,
      0x15, 0x00, 0x25, 0x01,
      0x75, 0x01, 0x95, 0x02,
      0x81, 0x02,
      0x75, 0x06, 0x95, 0x01,
      0x81, 0x03,
      0x05, 0x01,
      0x15, 0x00, 0x26, 0xa0, 0x05,
      0x75, 0x10, 0x95, 0x01,
      0x09, 0x30,
      0x81, 0x02,
      0x26, 0x1c, 0x02,
      0x09, 0x31,
      0x81, 0x02,
      0xc0,
      0xc0,
  };
  TouchLayout oem_layout{};
  assert(parse_descriptor(
      std::string_view(reinterpret_cast<const char*>(oem_single_touch), sizeof oem_single_touch),
      &oem_layout));
  assert(oem_layout.uses_report_ids && oem_layout.report_id == 1 && oem_layout.report_bytes == 6);
  assert(oem_layout.slot_count == 1 && oem_layout.width == 1440 && oem_layout.height == 540);
  Contact oem_contacts[kMaxTouchSlots]{};
  uint8_t oem_mask = 0;
  bool oem_serial = false;
  assert(decode_report_contacts(oem_layout, std::string_view("\x01\x03\xd0\x02\x0e\x01", 6),
                                oem_contacts, oem_mask, oem_serial));
  assert(!oem_serial && oem_mask == 1 && oem_contacts[0].down);
  assert(oem_contacts[0].x == 0.5f && oem_contacts[0].y == 0.5f);
  assert(decode_report_contacts(oem_layout, std::string_view("\x01\x02\xd0\x02\x0e\x01", 6),
                                oem_contacts, oem_mask, oem_serial));
  assert(!oem_contacts[0].down);

  static constexpr uint8_t oem_knob[] = {
      0x05, 0x01, 0x09, 0x08, 0xa1, 0x01,
      0x05, 0x09, 0x19, 0x01, 0x29, 0x01, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
      0x05, 0x01, 0x09, 0x39, 0x15, 0x00, 0x25, 0x07, 0x75, 0x04, 0x95, 0x01, 0x81, 0x02,
      0x75, 0x03, 0x95, 0x01, 0x81, 0x03,
      0x09, 0x38, 0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x01, 0x81, 0x06,
      0xc0,
  };
  ButtonLayout knob_layout{};
  assert(parse_button_descriptor(
      std::string_view(reinterpret_cast<const char*>(oem_knob), sizeof oem_knob), &knob_layout));
  ButtonState knob_state{};
  ScrollDelta scroll{};
  assert(decode_button_report_ex(knob_layout, knob_state, std::string_view("\x01\x03", 2),
                                 edges, edge_count, &scroll));
  assert(scroll.y == 3 && scroll.z == 0);
  assert(edge_count == 2 && edges[0].page == 0x0c && edges[0].usage == 0x41 && edges[0].down);
  assert(edges[1].page == 0x01 && edges[1].usage == 0x90 && edges[1].down);

  static constexpr uint8_t oem_rich_ctrl[] = {
      0x05, 0x0c, 0x09, 0x01, 0xa1, 0x01,
      0x0a, 0x24, 0x02, 0x15, 0x00, 0x25, 0x01, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
      0x15, 0x00, 0x26, 0xff, 0x02, 0x19, 0x00, 0x2a, 0xff, 0x02, 0x75, 0x10, 0x95, 0x02, 0x81, 0x00,
      0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0xff, 0x25, 0x01, 0x75, 0x08, 0x95, 0x02, 0x81, 0x02,
      0x09, 0x37, 0x15, 0xf8, 0x25, 0x07, 0x75, 0x04, 0x95, 0x01, 0x81, 0x06,
      0x75, 0x04, 0x95, 0x01, 0x81, 0x03,
      0xc0,
  };
  ButtonLayout rich_layout{};
  assert(parse_button_descriptor(
      std::string_view(reinterpret_cast<const char*>(oem_rich_ctrl), sizeof oem_rich_ctrl),
      &rich_layout));
  assert(rich_layout.expected_bytes(0) == 8);
  ButtonState rich_state{};
  static constexpr uint8_t rich_pkt1[8] = {0x01, 0xcf, 0x00, 0x41, 0x00, 0x01, 0xff, 0x0e};
  assert(decode_button_report_ex(rich_layout, rich_state,
                                 std::string_view(reinterpret_cast<const char*>(rich_pkt1), sizeof rich_pkt1),
                                 edges, edge_count, &scroll));
  assert(scroll.x == 0 && scroll.y == 0 && scroll.z == -2);
  assert(edge_count == 5);
  assert(edges[0].page == 0x0c && edges[0].usage == 0x224 && edges[0].down);
  assert(edges[1].page == 0x01 && edges[1].usage == 0x90 && edges[1].down);
  assert(edges[2].page == 0x01 && edges[2].usage == 0x92 && edges[2].down);
  assert(edges[3].page == 0x0c && edges[3].usage == 0xcf && edges[3].down);
  assert(edges[4].page == 0x0c && edges[4].usage == 0x41 && edges[4].down);
  static constexpr uint8_t rich_pkt2[8] = {0x01, 0xcf, 0x00, 0x00, 0x00, 0x01, 0xff, 0x00};
  assert(decode_button_report_ex(rich_layout, rich_state,
                                 std::string_view(reinterpret_cast<const char*>(rich_pkt2), sizeof rich_pkt2),
                                 edges, edge_count, &scroll));
  assert(scroll.z == 0 && edge_count == 1);
  assert(edges[0].page == 0x0c && edges[0].usage == 0x41 && !edges[0].down);
  release_all_buttons(rich_layout, rich_state, edges, edge_count);
  assert(edge_count == 4 && rich_state.pressed_mask == 0 && rich_state.axis_dir_mask == 0 &&
         !rich_state.has_array_pressed());

  static constexpr uint8_t bmw_axes_ctrl[] = {
      0x05, 0x01, 0x09, 0x08, 0xa1, 0x01,
      0x09, 0x30, 0x09, 0x31, 0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x02, 0x81, 0x02,
      0xc0,
  };
  ButtonLayout bmw_axes_layout{};
  assert(parse_button_descriptor(
      std::string_view(reinterpret_cast<const char*>(bmw_axes_ctrl), sizeof bmw_axes_ctrl),
      &bmw_axes_layout));
  ButtonState bmw_axes_state{};
  assert(decode_button_report_ex(bmw_axes_layout, bmw_axes_state, std::string_view("\x03\xfb", 2),
                                 edges, edge_count, &scroll));
  assert(edge_count == 0);
  assert(decode_button_report_ex(bmw_axes_layout, bmw_axes_state, std::string_view("\x10\x81", 2),
                                 edges, edge_count, &scroll));
  assert(edge_count == 2);
  assert(edges[0].page == 0x01 && edges[0].usage == 0x90 && edges[0].down);
  assert(edges[1].page == 0x01 && edges[1].usage == 0x92 && edges[1].down);
  assert(decode_button_report_ex(bmw_axes_layout, bmw_axes_state, std::string_view("\x02\xfe", 2),
                                 edges, edge_count, &scroll));
  assert(edge_count == 2 && !edges[0].down && !edges[1].down);

  static constexpr uint8_t unsigned_axes_ctrl[] = {
      0x05, 0x01, 0x09, 0x08, 0xa1, 0x01,
      0x09, 0x30, 0x09, 0x31, 0x15, 0x00, 0x25, 0xff, 0x75, 0x08, 0x95, 0x02, 0x81, 0x02,
      0xc0,
  };
  ButtonLayout uaxes_layout{};
  assert(parse_button_descriptor(
      std::string_view(reinterpret_cast<const char*>(unsigned_axes_ctrl), sizeof unsigned_axes_ctrl),
      &uaxes_layout));
  assert(uaxes_layout.field_count == 2 && uaxes_layout.fields[0].logical_min == 0 &&
         uaxes_layout.fields[0].logical_max == 255);
  ButtonState uaxes_state{};
  assert(decode_button_report_ex(uaxes_layout, uaxes_state, std::string_view("\x80\x80", 2),
                                 edges, edge_count, &scroll));
  assert(edge_count == 0);
  assert(decode_button_report_ex(uaxes_layout, uaxes_state, std::string_view("\x0a\xf0", 2),
                                 edges, edge_count, &scroll));
  assert(edge_count == 2);
  assert(edges[0].page == 0x01 && edges[0].usage == 0x91 && edges[0].down);
  assert(edges[1].page == 0x01 && edges[1].usage == 0x93 && edges[1].down);

  static constexpr uint8_t dual_array_ctrl[] = {
      0x05, 0x0c, 0x09, 0x01, 0xa1, 0x01,
      0x85, 0x01,
      0x15, 0x01, 0x25, 0x03,
      0x09, 0xcd, 0x09, 0xb5, 0x09, 0xcf,
      0x75, 0x08, 0x95, 0x01, 0x81, 0x00,
      0x85, 0x02,
      0x15, 0x01, 0x25, 0x03,
      0x19, 0xb5, 0x29, 0xb7,
      0x75, 0x08, 0x95, 0x01, 0x81, 0x00,
      0xc0,
  };
  ButtonLayout dual_arr_layout{};
  assert(parse_button_descriptor(
      std::string_view(reinterpret_cast<const char*>(dual_array_ctrl), sizeof dual_array_ctrl),
      &dual_arr_layout));
  assert(dual_arr_layout.array_group_count == 2);
  ButtonState dual_arr_state{};
  assert(decode_button_report_ex(dual_arr_layout, dual_arr_state, std::string_view("\x01\x03", 2),
                                 edges, edge_count, &scroll));
  assert(edge_count == 1 && edges[0].page == 0x0c && edges[0].usage == 0xcf && edges[0].down);
  assert(decode_button_report_ex(dual_arr_layout, dual_arr_state, std::string_view("\x02\x00", 2),
                                 edges, edge_count, &scroll));
  assert(edge_count == 0);
  assert(decode_button_report_ex(dual_arr_layout, dual_arr_state, std::string_view("\x02\x02", 2),
                                 edges, edge_count, &scroll));
  assert(edge_count == 1 && edges[0].page == 0x0c && edges[0].usage == 0xb6 && edges[0].down);
  assert(decode_button_report_ex(dual_arr_layout, dual_arr_state, std::string_view("\x02\x01", 2),
                                 edges, edge_count, &scroll));
  assert(edge_count == 2 && !edges[0].down && edges[0].usage == 0xb6 && edges[1].down && edges[1].usage == 0xb5);
  assert(decode_button_report_ex(dual_arr_layout, dual_arr_state, std::string_view("\x01\x02", 2),
                                 edges, edge_count, &scroll));
  assert(edge_count == 1 && !edges[0].down && edges[0].usage == 0xcf);
  assert(decode_button_report_ex(dual_arr_layout, dual_arr_state, std::string_view("\x01\x00", 2),
                                 edges, edge_count, &scroll));
  assert(edge_count == 0);
  release_all_buttons(dual_arr_layout, dual_arr_state, edges, edge_count);
  assert(edge_count == 1 && !edges[0].down && edges[0].usage == 0xb5 && !dual_arr_state.has_array_pressed());

  static constexpr uint8_t unmapped_array_ctrl[] = {
      0x05, 0x0c, 0x09, 0x01, 0xa1, 0x01,
      0x15, 0x00, 0x25, 0x10, 0x75, 0x08, 0x95, 0x01, 0x81, 0x00,
      0xc0,
  };
  ButtonLayout bad_arr_layout{};
  assert(!parse_button_descriptor(
      std::string_view(reinterpret_cast<const char*>(unmapped_array_ctrl), sizeof unmapped_array_ctrl),
      &bad_arr_layout));

  static constexpr uint8_t serial_mt[] = {
      0x05, 0x0d, 0x09, 0x04, 0xa1, 0x01,
      0x09, 0x22, 0xa1, 0x02,
      0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
      0x75, 0x07, 0x95, 0x01, 0x81, 0x03,
      0x09, 0x51, 0x15, 0x00, 0x25, 0xff, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
      0x05, 0x01, 0x15, 0x00, 0x26, 0xe8, 0x03, 0x75, 0x10, 0x95, 0x01,
      0x09, 0x30, 0x81, 0x02,
      0x09, 0x31, 0x81, 0x02,
      0xc0,
      0x05, 0x0d, 0x09, 0x54, 0x15, 0x00, 0x25, 0x0a, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
      0xc0,
  };
  TouchLayout serial_layout{};
  assert(parse_descriptor(
      std::string_view(reinterpret_cast<const char*>(serial_mt), sizeof serial_mt), &serial_layout));
  assert(serial_layout.serial_contacts && serial_layout.report_bytes == 7 &&
         serial_layout.width == 1000 && serial_layout.height == 1000);
  TouchTracker tracker{};
  auto make_serial = [](uint8_t tip, uint8_t cid, uint16_t x, uint16_t y, uint8_t cc) {
    char buf[7] = {static_cast<char>(tip), static_cast<char>(cid),
                   static_cast<char>(x & 0xff), static_cast<char>(x >> 8),
                   static_cast<char>(y & 0xff), static_cast<char>(y >> 8),
                   static_cast<char>(cc)};
    return std::string(buf, sizeof buf);
  };
  Contact tracked[kMaxTouchSlots]{};
  assert(tracker.decode(serial_layout, make_serial(1, 1, 200, 300, 2), tracked));
  assert(tracked[0].down && !tracked[1].down && tracker.find_slot(1) == 0);
  assert(tracker.decode(serial_layout, make_serial(1, 6, 800, 700, 0), tracked));
  assert(tracked[0].down && tracked[1].down);
  assert(tracker.find_slot(1) == 0 && tracker.find_slot(6) == 1);
  assert(tracked[0].x == 0.2f && tracked[1].x == 0.8f);
  assert(tracker.decode(serial_layout, make_serial(0, 1, 200, 300, 2), tracked));
  assert(!tracked[0].down && tracked[1].down && tracker.find_slot(1) == -1);
  assert(tracker.decode(serial_layout, make_serial(1, 6, 850, 700, 0), tracked));
  assert(!tracked[0].down && tracked[1].down && tracked[1].x == 0.85f);
  assert(tracker.decode(serial_layout, make_serial(1, 11, 500, 500, 2), tracked));
  assert(tracker.decode(serial_layout, make_serial(1, 6, 850, 700, 0), tracked));
  assert(tracker.find_slot(11) == 0 && tracker.find_slot(6) == 1 && tracked[0].down && tracked[1].down);
  TouchQueue mtq{};
  int mt_src = mtq.attach(77);
  for (unsigned i = 0; i < TouchQueue::capacity + 10; ++i) {
    TouchFrame tf{};
    assert(tracker.decode(serial_layout, make_serial(1, 11, 500, 500, 2), tf.finger));
    assert(mtq.push(mt_src, tf));
    assert(tracker.decode(serial_layout, make_serial(1, 6, static_cast<uint16_t>(600 + i), 700, 0), tf.finger));
    assert(mtq.push(mt_src, tf));
  }
  {
    TouchFrame tf{};
    assert(tracker.decode(serial_layout, make_serial(0, 11, 500, 500, 2), tf.finger));
    assert(mtq.push(mt_src, tf));
    assert(tracker.decode(serial_layout, make_serial(1, 6, 900, 700, 0), tf.finger));
    assert(mtq.push(mt_src, tf));
  }
  TouchFrame last_tf{};
  while (mtq.pop(frame)) last_tf = frame;
  assert(!last_tf.finger[0].down && last_tf.finger[1].down && last_tf.finger[1].x == 0.9f);
  assert(tracker.decode(serial_layout, make_serial(0, 0, 0, 0, 0), tracked));
  for (size_t i = 0; i < kMaxTouchSlots; ++i) assert(!tracked[i].down);

  static constexpr uint8_t parallel_2slot[] = {
      0x05, 0x0d, 0x09, 0x04, 0xa1, 0x01,
      0x09, 0x22, 0xa1, 0x02,
      0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
      0x75, 0x07, 0x95, 0x01, 0x81, 0x03,
      0x09, 0x51, 0x15, 0x00, 0x25, 0xff, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
      0x05, 0x01, 0x15, 0x00, 0x26, 0xe8, 0x03, 0x75, 0x10, 0x95, 0x01,
      0x09, 0x30, 0x81, 0x02, 0x09, 0x31, 0x81, 0x02,
      0xc0,
      0x05, 0x0d, 0x09, 0x22, 0xa1, 0x02,
      0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
      0x75, 0x07, 0x95, 0x01, 0x81, 0x03,
      0x09, 0x51, 0x15, 0x00, 0x25, 0xff, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
      0x05, 0x01, 0x15, 0x00, 0x26, 0xe8, 0x03, 0x75, 0x10, 0x95, 0x01,
      0x09, 0x30, 0x81, 0x02, 0x09, 0x31, 0x81, 0x02,
      0xc0,
      0xc0,
  };
  TouchLayout par_layout{};
  assert(parse_descriptor(
      std::string_view(reinterpret_cast<const char*>(parallel_2slot), sizeof parallel_2slot), &par_layout));
  assert(par_layout.slot_count == 2 && par_layout.report_bytes == 12);
  auto make_par = [](uint8_t t0, uint8_t id0, uint16_t x0, uint16_t y0,
                     uint8_t t1, uint8_t id1, uint16_t x1, uint16_t y1) {
    char buf[12] = {
        static_cast<char>(t0), static_cast<char>(id0),
        static_cast<char>(x0 & 0xff), static_cast<char>(x0 >> 8),
        static_cast<char>(y0 & 0xff), static_cast<char>(y0 >> 8),
        static_cast<char>(t1), static_cast<char>(id1),
        static_cast<char>(x1 & 0xff), static_cast<char>(x1 >> 8),
        static_cast<char>(y1 & 0xff), static_cast<char>(y1 >> 8),
    };
    return std::string(buf, sizeof buf);
  };
  TouchTracker ptracker{};
  uint8_t rmask = 0;
  assert(ptracker.decode(par_layout, make_par(1, 1, 500, 500, 0, 0, 0, 0), tracked, &rmask));
  assert(ptracker.find_slot(1) == 0 && tracked[0].down && !tracked[1].down && rmask == 0);
  assert(ptracker.decode(par_layout, make_par(0, 1, 500, 500, 1, 6, 500, 500), tracked, &rmask));
  assert(!tracked[0].down && tracked[1].down && ptracker.find_slot(1) == -1 && ptracker.find_slot(6) == 1 && rmask == 0);
  assert(ptracker.decode(par_layout, make_par(0, 6, 500, 500, 1, 7, 500, 500), tracked, &rmask));
  assert(tracked[0].down && !tracked[1].down && ptracker.find_slot(6) == -1 && ptracker.find_slot(7) == 0 && rmask == 0);
  assert(ptracker.decode(par_layout, make_par(0, 7, 500, 500, 1, 6, 500, 500), tracked, &rmask));
  assert(!tracked[0].down && tracked[1].down && ptracker.find_slot(7) == -1 && ptracker.find_slot(6) == 1 && rmask == 0);
  assert(ptracker.decode(par_layout, make_par(1, 2, 100, 100, 1, 3, 200, 200), tracked, &rmask));
  assert(ptracker.decode(par_layout, make_par(1, 4, 300, 300, 1, 5, 400, 400), tracked, &rmask));
  assert(ptracker.find_slot(6) == 1 && ptracker.find_slot(5) >= 0);
  assert(ptracker.decode(par_layout, make_par(0, 6, 500, 500, 1, 9, 500, 500), tracked, &rmask));
  assert((rmask & (1u << 1)) != 0 && tracked[1].down && ptracker.find_slot(9) == 1);

  TouchTracker lead_zero_tracker{};
  assert(lead_zero_tracker.decode(par_layout, make_par(0, 0, 0, 0, 1, 0, 500, 500), tracked, &rmask));
  assert(lead_zero_tracker.find_slot(0) == 0 && tracked[0].down && !tracked[1].down && rmask == 0);
  assert(lead_zero_tracker.decode(par_layout, make_par(0, 0, 0, 0, 1, 0, 500, 500), tracked, &rmask));
  assert(lead_zero_tracker.find_slot(0) == 0 && tracked[0].down && !tracked[1].down && rmask == 0);
  assert(lead_zero_tracker.decode(par_layout, make_par(0, 0, 0, 0, 1, 0, 520, 500), tracked, &rmask));
  assert(lead_zero_tracker.find_slot(0) == 0 && tracked[0].down && tracked[0].x == 0.52f &&
         !tracked[1].down && rmask == 0);
  assert(lead_zero_tracker.decode(par_layout, make_par(0, 0, 0, 0, 0, 0, 520, 500), tracked, &rmask));
  assert(lead_zero_tracker.find_slot(0) == -1 && !tracked[0].down && !tracked[1].down && rmask == 0);

  ControlQueue cq{};
  bool is_first = false;
  int gen1 = cq.attach(100, &is_first);
  assert(is_first && gen1 > 0 && cq.refs == 1);
  int src1 = cq.publish();
  assert(src1 > 0 && cq.is_owner(gen1));
  ControlEvent survivor_up{gen1, 1, 0x0c, 0xcd, false, false, 0, 0, 0};
  assert(cq.push_batch(gen1, &survivor_up, 1));
  for (unsigned i = 1; i < ControlQueue::kNormalCapacity - 1; ++i) {
    ControlEvent k{gen1, i + 1, 0x0c, static_cast<uint16_t>(0x100 + i), true, false, 0, 0, 0};
    assert(cq.push_batch(gen1, &k, 1));
  }
  ControlEvent two_keys[2] = {
      {gen1, 100, 0x0c, 0xcf, true, false, 0, 0, 0},
      {gen1, 100, 0x0c, 0x41, true, false, 0, 0, 0},
  };
  assert(!cq.push_batch(gen1, two_keys, 2));
  assert(cq.count == ControlQueue::kNormalCapacity - 1);
  assert(cq.push_batch(gen1, &two_keys[0], 1));
  assert(cq.count == ControlQueue::kNormalCapacity);
  int gen1b = cq.attach(100, &is_first);
  assert(!is_first && gen1b == gen1 && cq.refs == 2);
  ControlEvent key_ups[2] = {
      {gen1, 0, 0x0c, 0xcf, false, false, 0, 0, 0},
      {gen1, 0, 0x0c, 0x41, false, false, 0, 0, 0},
  };
  assert(cq.push_batch(gen1, key_ups, 2, true));
  assert(cq.count == ControlQueue::kNormalCapacity + 2);
  ControlEvent head_ev{};
  assert(cq.pop(head_ev) && !head_ev.is_scroll && head_ev.page == 0x0c && head_ev.usage == 0xcd && !head_ev.down);
  int cwakes = 0;
  bool was_last = true;
  assert(cq.detach(gen1, [&] { ++cwakes; }, &was_last));
  assert(!was_last && cwakes == 0 && cq.refs == 1 && cq.is_owner(gen1));
  int pid_during_wake = 0;
  assert(cq.detach(gen1, [&] {
    pid_during_wake = cq.producer_pid;
    assert(cq.source == 0 && cq.owner_gen == 0 && cq.count == 0);
    ++cwakes;
  }, &was_last));
  assert(was_last && pid_during_wake == 100 && cq.producer_pid == 0 && cwakes == 1);
  assert(!cq.is_owner(gen1) && !cq.push_batch(gen1, key_ups, 1));
  int gen2 = cq.attach(101, &is_first);
  assert(is_first && gen2 != gen1 && cq.publish() > src1);
  assert(!cq.detach(gen1, [&] { ++cwakes; }));
  assert(cq.is_owner(gen2));

  static constexpr uint8_t mixed_cc_desc[] = {
      0x05, 0x0d, 0x09, 0x04, 0xa1, 0x01,
      0x85, 0x01, 0x09, 0x22, 0xa1, 0x02,
      0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
      0x75, 0x07, 0x95, 0x01, 0x81, 0x03,
      0x05, 0x01, 0x15, 0x00, 0x26, 0xe8, 0x03, 0x75, 0x10, 0x95, 0x01,
      0x09, 0x30, 0x81, 0x02, 0x09, 0x31, 0x81, 0x02,
      0xc0,
      0x85, 0x02, 0x05, 0x0d, 0x09, 0x54, 0x15, 0x00, 0x25, 0x0a,
      0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
      0xc0,
  };
  TouchLayout bad_touch{};
  assert(!parse_descriptor(
      std::string_view(reinterpret_cast<const char*>(mixed_cc_desc), sizeof mixed_cc_desc),
      &bad_touch));

  static constexpr uint8_t second_cc_other_rid[] = {
      0x05, 0x0d, 0x09, 0x04, 0xa1, 0x01,
      0x85, 0x01, 0x09, 0x22, 0xa1, 0x02,
      0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
      0x75, 0x07, 0x95, 0x01, 0x81, 0x03,
      0x05, 0x01, 0x15, 0x00, 0x26, 0xe8, 0x03, 0x75, 0x10, 0x95, 0x01,
      0x09, 0x30, 0x81, 0x02, 0x09, 0x31, 0x81, 0x02,
      0xc0,
      0x05, 0x0d, 0x09, 0x54, 0x15, 0x00, 0x25, 0x0a, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
      0x85, 0x02, 0x05, 0x0d, 0x09, 0x54, 0x15, 0x00, 0x25, 0x0a, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
      0xc0,
  };
  assert(!parse_descriptor(
      std::string_view(reinterpret_cast<const char*>(second_cc_other_rid), sizeof second_cc_other_rid),
      &bad_touch));

  static constexpr uint8_t mixed_y_desc[] = {
      0x05, 0x0d, 0x09, 0x04, 0xa1, 0x01,
      0x85, 0x01, 0x09, 0x22, 0xa1, 0x02,
      0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
      0x75, 0x07, 0x95, 0x01, 0x81, 0x03,
      0x05, 0x01, 0x15, 0x00, 0x26, 0xe8, 0x03, 0x75, 0x10, 0x95, 0x01,
      0x09, 0x30, 0x81, 0x02,
      0x85, 0x02, 0x09, 0x31, 0x81, 0x02,
      0xc0, 0xc0,
  };
  assert(!parse_descriptor(
      std::string_view(reinterpret_cast<const char*>(mixed_y_desc), sizeof mixed_y_desc),
      &bad_touch));

  static constexpr uint8_t mixed_tip_desc[] = {
      0x05, 0x0d, 0x09, 0x04, 0xa1, 0x01,
      0x85, 0x02, 0x09, 0x22, 0xa1, 0x02,
      0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
      0x75, 0x07, 0x95, 0x01, 0x81, 0x03,
      0x85, 0x01, 0x05, 0x01, 0x15, 0x00, 0x26, 0xe8, 0x03, 0x75, 0x10, 0x95, 0x01,
      0x09, 0x30, 0x81, 0x02, 0x09, 0x31, 0x81, 0x02,
      0xc0, 0xc0,
  };
  assert(!parse_descriptor(
      std::string_view(reinterpret_cast<const char*>(mixed_tip_desc), sizeof mixed_tip_desc),
      &bad_touch));

  static constexpr uint8_t mixed_slot_desc[] = {
      0x05, 0x0d, 0x09, 0x04, 0xa1, 0x01,
      0x85, 0x01, 0x09, 0x22, 0xa1, 0x02,
      0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
      0x75, 0x07, 0x95, 0x01, 0x81, 0x03,
      0x05, 0x01, 0x15, 0x00, 0x26, 0xe8, 0x03, 0x75, 0x10, 0x95, 0x01,
      0x09, 0x30, 0x81, 0x02, 0x09, 0x31, 0x81, 0x02,
      0x85, 0x02, 0x05, 0x0d, 0x09, 0x51, 0x15, 0x00, 0x25, 0xff, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
      0xc0, 0xc0,
  };
  assert(!parse_descriptor(
      std::string_view(reinterpret_cast<const char*>(mixed_slot_desc), sizeof mixed_slot_desc),
      &bad_touch));

  static constexpr uint8_t mixed_range_desc[] = {
      0x05, 0x0d, 0x09, 0x04, 0xa1, 0x01,
      0x85, 0x01, 0x09, 0x22, 0xa1, 0x02,
      0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
      0x75, 0x07, 0x95, 0x01, 0x81, 0x03,
      0x05, 0x01, 0x15, 0x00, 0x26, 0xe8, 0x03, 0x75, 0x10, 0x95, 0x01,
      0x09, 0x30, 0x81, 0x02, 0x09, 0x31, 0x81, 0x02,
      0x85, 0x02, 0x05, 0x0d, 0x09, 0x32, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
      0x75, 0x07, 0x95, 0x01, 0x81, 0x03,
      0xc0, 0xc0,
  };
  assert(!parse_descriptor(
      std::string_view(reinterpret_cast<const char*>(mixed_range_desc), sizeof mixed_range_desc),
      &bad_touch));

  static constexpr uint8_t vendor_other_rid_desc[] = {
      0x05, 0x0d, 0x09, 0x04, 0xa1, 0x01,
      0x85, 0x01, 0x09, 0x22, 0xa1, 0x02,
      0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
      0x75, 0x07, 0x95, 0x01, 0x81, 0x03,
      0x05, 0x01, 0x15, 0x00, 0x26, 0xe8, 0x03, 0x75, 0x10, 0x95, 0x01,
      0x09, 0x30, 0x81, 0x02, 0x09, 0x31, 0x81, 0x02,
      0xc0,
      0x85, 0x02, 0x06, 0x00, 0xff, 0x09, 0x01, 0x15, 0x00, 0x26, 0xff, 0x00,
      0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
      0xc0,
  };
  TouchLayout vendor_rid_layout{};
  assert(parse_descriptor(
      std::string_view(reinterpret_cast<const char*>(vendor_other_rid_desc), sizeof vendor_other_rid_desc),
      &vendor_rid_layout));
  assert(vendor_rid_layout.uses_report_ids && vendor_rid_layout.report_id == 1 &&
         vendor_rid_layout.report_bytes == 6);

  static constexpr uint8_t wide_signed_touch[] = {
      0x05, 0x0d, 0x09, 0x04, 0xa1, 0x01,
      0x09, 0x22, 0xa1, 0x02,
      0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
      0x75, 0x07, 0x95, 0x01, 0x81, 0x03,
      0x05, 0x01, 0x15, 0x9c, 0x27, 0xff, 0xff, 0xff, 0x7f, 0x75, 0x20, 0x95, 0x01,
      0x09, 0x30, 0x81, 0x02, 0x09, 0x31, 0x81, 0x02,
      0xc0, 0xc0,
  };
  TouchLayout wide_layout{};
  assert(parse_descriptor(
      std::string_view(reinterpret_cast<const char*>(wide_signed_touch), sizeof wide_signed_touch),
      &wide_layout));
  assert(wide_layout.width == 65535 && wide_layout.height == 65535);
  Contact wide_contacts[kMaxTouchSlots]{};
  TouchTracker wide_tracker{};
  static constexpr uint8_t wide_pkt[9] = {1, 0, 0, 0, 0, 0, 0, 0, 0};
  assert(wide_tracker.decode(
      wide_layout, std::string_view(reinterpret_cast<const char*>(wide_pkt), sizeof wide_pkt),
      wide_contacts));
  assert(wide_contacts[0].down && wide_contacts[0].x >= 0.0f && wide_contacts[0].x < 0.001f);

  static constexpr uint8_t u32_touch[] = {
      0x05, 0x0d, 0x09, 0x04, 0xa1, 0x01,
      0x09, 0x22, 0xa1, 0x02,
      0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
      0x75, 0x07, 0x95, 0x01, 0x81, 0x03,
      0x05, 0x01, 0x15, 0x00, 0x27, 0xff, 0xff, 0xff, 0x7f, 0x75, 0x20, 0x95, 0x01,
      0x09, 0x30, 0x81, 0x02, 0x09, 0x31, 0x81, 0x02,
      0xc0, 0xc0,
  };
  TouchLayout u32_layout{};
  assert(parse_descriptor(
      std::string_view(reinterpret_cast<const char*>(u32_touch), sizeof u32_touch), &u32_layout));
  TouchTracker u32_tracker{};
  static constexpr uint8_t u32_pkt[9] = {1, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00};
  assert(u32_tracker.decode(
      u32_layout, std::string_view(reinterpret_cast<const char*>(u32_pkt), sizeof u32_pkt),
      wide_contacts));
  assert(wide_contacts[0].down && wide_contacts[0].x == 1.0f && wide_contacts[0].y == 0.0f);

  static constexpr uint8_t overflow_axis_ctrl[] = {
      0x05, 0x01, 0x09, 0x08, 0xa1, 0x01,
      0x09, 0x30, 0x17, 0x00, 0x00, 0x00, 0x80, 0x25, 0x00, 0x75, 0x10, 0x95, 0x01, 0x81, 0x02,
      0xc0,
  };
  ButtonLayout overflow_axis_layout{};
  assert(!parse_button_descriptor(
      std::string_view(reinterpret_cast<const char*>(overflow_axis_ctrl), sizeof overflow_axis_ctrl),
      &overflow_axis_layout));

  static constexpr uint8_t full_s32_axis_ctrl[] = {
      0x05, 0x01, 0x09, 0x08, 0xa1, 0x01,
      0x09, 0x30, 0x17, 0x00, 0x00, 0x00, 0x80, 0x27, 0xff, 0xff, 0xff, 0x7f,
      0x75, 0x10, 0x95, 0x01, 0x81, 0x02,
      0xc0,
  };
  ButtonLayout full_s32_layout{};
  assert(parse_button_descriptor(
      std::string_view(reinterpret_cast<const char*>(full_s32_axis_ctrl), sizeof full_s32_axis_ctrl),
      &full_s32_layout));
  ButtonState full_s32_state{};
  assert(decode_button_report_ex(full_s32_layout, full_s32_state, std::string_view("\x00\x80", 2),
                                 edges, edge_count, &scroll));
  assert(edge_count == 0);

  static constexpr uint8_t cc_before_finger_desc[] = {
      0x05, 0x0d, 0x09, 0x04, 0xa1, 0x01,
      0x85, 0x01, 0x09, 0x54, 0x15, 0x00, 0x25, 0x0a, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
      0x09, 0x22, 0xa1, 0x02,
      0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
      0x75, 0x07, 0x95, 0x01, 0x81, 0x03,
      0x05, 0x01, 0x15, 0x00, 0x26, 0xe8, 0x03, 0x75, 0x10, 0x95, 0x01,
      0x09, 0x30, 0x81, 0x02, 0x09, 0x31, 0x81, 0x02,
      0xc0, 0xc0,
  };
  TouchLayout cc_first_layout{};
  assert(parse_descriptor(
      std::string_view(reinterpret_cast<const char*>(cc_before_finger_desc), sizeof cc_before_finger_desc),
      &cc_first_layout));
  assert(cc_first_layout.report_id == 1 && cc_first_layout.contact_count.present &&
         cc_first_layout.contact_count.bit_offset == 0);

  ButtonArrayGroup extreme_group{};
  extreme_group.logical_min = INT32_MIN;
  extreme_group.logical_max = INT32_MAX;
  extreme_group.is_range = true;
  extreme_group.page = 0x0cu;
  extreme_group.usage_min = 0x40u;
  extreme_group.usage_max = 0x50u;
  assert(extreme_group.map_selector(INT32_MAX) == 0);
  assert(extreme_group.map_selector(INT32_MIN) == 0x40u);

  static constexpr uint8_t signed_hat8_ctrl[] = {
      0x05, 0x01, 0x09, 0x08, 0xa1, 0x01,
      0x09, 0x39, 0x15, 0xff, 0x25, 0x06, 0x75, 0x04, 0x95, 0x01, 0x81, 0x42,
      0x75, 0x04, 0x95, 0x01, 0x81, 0x03,
      0xc0,
  };
  ButtonLayout signed_hat8_layout{};
  assert(parse_button_descriptor(
      std::string_view(reinterpret_cast<const char*>(signed_hat8_ctrl), sizeof signed_hat8_ctrl),
      &signed_hat8_layout));
  ButtonState signed_hat8_state{};
  assert(decode_button_report_ex(signed_hat8_layout, signed_hat8_state, std::string_view("\x0f", 1),
                                 edges, edge_count, &scroll));
  assert(edge_count == 1 && edges[0].page == 0x01u && edges[0].usage == 0x90u && edges[0].down);
  assert(decode_button_report_ex(signed_hat8_layout, signed_hat8_state, std::string_view("\x00", 1),
                                 edges, edge_count, &scroll));
  assert(edge_count == 1 && edges[0].page == 0x01u && edges[0].usage == 0x92u && edges[0].down);
  assert(decode_button_report_ex(signed_hat8_layout, signed_hat8_state, std::string_view("\x07", 1),
                                 edges, edge_count, &scroll));
  assert(edge_count == 2 && !edges[0].down && !edges[1].down);
  assert(decode_button_report_ex(signed_hat8_layout, signed_hat8_state, std::string_view("\x08", 1),
                                 edges, edge_count, &scroll));
  assert(edge_count == 0);

  static constexpr uint8_t signed_hat4_ctrl[] = {
      0x05, 0x01, 0x09, 0x08, 0xa1, 0x01,
      0x09, 0x39, 0x15, 0xfe, 0x25, 0x01, 0x75, 0x03, 0x95, 0x01, 0x81, 0x42,
      0x75, 0x05, 0x95, 0x01, 0x81, 0x03,
      0xc0,
  };
  ButtonLayout signed_hat4_layout{};
  assert(parse_button_descriptor(
      std::string_view(reinterpret_cast<const char*>(signed_hat4_ctrl), sizeof signed_hat4_ctrl),
      &signed_hat4_layout));
  ButtonState signed_hat4_state{};
  assert(decode_button_report_ex(signed_hat4_layout, signed_hat4_state, std::string_view("\x06", 1),
                                 edges, edge_count, &scroll));
  assert(edge_count == 1 && edges[0].usage == 0x90u && edges[0].down);
  assert(decode_button_report_ex(signed_hat4_layout, signed_hat4_state, std::string_view("\x01", 1),
                                 edges, edge_count, &scroll));
  assert(edge_count == 2 && edges[0].usage == 0x90u && !edges[0].down &&
         edges[1].usage == 0x93u && edges[1].down);
  assert(decode_button_report_ex(signed_hat4_layout, signed_hat4_state, std::string_view("\x02", 1),
                                 edges, edge_count, &scroll));
  assert(edge_count == 1 && edges[0].usage == 0x93u && !edges[0].down);

  static constexpr uint8_t hat_and_axis_split[] = {
      0x05, 0x01, 0x09, 0x08, 0xa1, 0x01,
      0x85, 0x01, 0x09, 0x39, 0x15, 0x00, 0x25, 0x07, 0x75, 0x08, 0x95, 0x01, 0x81, 0x42,
      0x85, 0x02, 0x09, 0x31, 0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
      0xc0,
  };
  ButtonLayout split_dpad_layout{};
  assert(parse_button_descriptor(
      std::string_view(reinterpret_cast<const char*>(hat_and_axis_split), sizeof hat_and_axis_split),
      &split_dpad_layout));
  ButtonState split_dpad_state{};
  assert(decode_button_report_ex(split_dpad_layout, split_dpad_state, std::string_view("\x01\x00", 2),
                                 edges, edge_count, &scroll));
  assert(edge_count == 1 && edges[0].usage == 0x90u && edges[0].down);
  assert(decode_button_report_ex(split_dpad_layout, split_dpad_state, std::string_view("\x02\x81", 2),
                                 edges, edge_count, &scroll));
  assert(edge_count == 0);
  assert(decode_button_report_ex(split_dpad_layout, split_dpad_state, std::string_view("\x02\x00", 2),
                                 edges, edge_count, &scroll));
  assert(edge_count == 0);
  assert(decode_button_report_ex(split_dpad_layout, split_dpad_state, std::string_view("\x01\x08", 2),
                                 edges, edge_count, &scroll));
  assert(edge_count == 1 && edges[0].usage == 0x90u && !edges[0].down);

  static constexpr uint8_t hat_and_axis_same[] = {
      0x05, 0x01, 0x09, 0x08, 0xa1, 0x01,
      0x09, 0x39, 0x15, 0x00, 0x25, 0x07, 0x75, 0x08, 0x95, 0x01, 0x81, 0x42,
      0x09, 0x31, 0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
      0xc0,
  };
  ButtonLayout same_dpad_layout{};
  assert(parse_button_descriptor(
      std::string_view(reinterpret_cast<const char*>(hat_and_axis_same), sizeof hat_and_axis_same),
      &same_dpad_layout));
  ButtonState same_dpad_state{};
  assert(decode_button_report_ex(same_dpad_layout, same_dpad_state, std::string_view("\x00\x81", 2),
                                 edges, edge_count, &scroll));
  assert(edge_count == 1 && edges[0].usage == 0x90u && edges[0].down);
  assert(decode_button_report_ex(same_dpad_layout, same_dpad_state, std::string_view("\x08\x81", 2),
                                 edges, edge_count, &scroll));
  assert(edge_count == 0);
  assert(decode_button_report_ex(same_dpad_layout, same_dpad_state, std::string_view("\x08\x00", 2),
                                 edges, edge_count, &scroll));
  assert(edge_count == 1 && edges[0].usage == 0x90u && !edges[0].down);

  static constexpr uint8_t dual_hat_ctrl[] = {
      0x05, 0x01, 0x09, 0x08, 0xa1, 0x01,
      0x09, 0x39, 0x15, 0x00, 0x25, 0x07, 0x75, 0x04, 0x95, 0x02, 0x81, 0x42,
      0xc0,
  };
  ButtonLayout dual_hat_layout{};
  assert(parse_button_descriptor(
      std::string_view(reinterpret_cast<const char*>(dual_hat_ctrl), sizeof dual_hat_ctrl),
      &dual_hat_layout));
  ButtonState dual_hat_state{};
  assert(decode_button_report_ex(dual_hat_layout, dual_hat_state, std::string_view("\x20", 1),
                                 edges, edge_count, &scroll));
  assert(edge_count == 2 && edges[0].usage == 0x90u && edges[0].down &&
         edges[1].usage == 0x92u && edges[1].down);
  assert(decode_button_report_ex(dual_hat_layout, dual_hat_state, std::string_view("\x28", 1),
                                 edges, edge_count, &scroll));
  assert(edge_count == 1 && edges[0].usage == 0x90u && !edges[0].down);
  assert(decode_button_report_ex(dual_hat_layout, dual_hat_state, std::string_view("\x88", 1),
                                 edges, edge_count, &scroll));
  assert(edge_count == 1 && edges[0].usage == 0x92u && !edges[0].down);

  static constexpr uint8_t full_buf_hat_ctrl[] = {
      0x05, 0x01, 0x09, 0x08, 0xa1, 0x01,
      0x05, 0x0c, 0x19, 0x30, 0x29, 0x4f, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x20, 0x81, 0x02,
      0x05, 0x01, 0x09, 0x39, 0x15, 0x00, 0x25, 0x07, 0x75, 0x04, 0x95, 0x01, 0x81, 0x42,
      0x75, 0x04, 0x95, 0x01, 0x81, 0x03,
      0xc0,
  };
  ButtonLayout full_hat_layout{};
  assert(parse_button_descriptor(
      std::string_view(reinterpret_cast<const char*>(full_buf_hat_ctrl), sizeof full_buf_hat_ctrl),
      &full_hat_layout));
  ButtonState full_hat_state{};
  assert(decode_button_report_ex(full_hat_layout, full_hat_state,
                                 std::string_view("\x00\x00\x00\x00\x00", 5),
                                 edges, edge_count, &scroll));
  assert(edge_count == 1 && edges[0].page == 0x01u && edges[0].usage == 0x90u && edges[0].down);
  assert(decode_button_report_ex(full_hat_layout, full_hat_state,
                                 std::string_view("\xff\xff\xff\xff\x08", 5),
                                 edges, edge_count, &scroll));
  assert(edge_count == 32);
  assert(edges[31].page == 0x01u && edges[31].usage == 0x90u && !edges[31].down);
  assert(full_hat_state.hat_dir_mask == 0u);
  assert(decode_button_report_ex(full_hat_layout, full_hat_state,
                                 std::string_view("\xff\xff\xff\xff\x08", 5),
                                 edges, edge_count, &scroll));
  assert(edge_count == 1 && edges[0].page == 0x0cu && edges[0].usage == 0x4fu && edges[0].down);
  assert(decode_button_report_ex(full_hat_layout, full_hat_state,
                                 std::string_view("\xff\xff\xff\xff\x08", 5),
                                 edges, edge_count, &scroll));
  assert(edge_count == 0);
  assert(decode_button_report_ex(full_hat_layout, full_hat_state,
                                 std::string_view("\xff\xff\xff\xff\x00", 5),
                                 edges, edge_count, &scroll));
  assert(edge_count == 1 && edges[0].page == 0x01u && edges[0].usage == 0x90u && edges[0].down);
  assert(decode_button_report_ex(full_hat_layout, full_hat_state,
                                 std::string_view("\x00\x00\x00\x00\x08", 5),
                                 edges, edge_count, &scroll));
  assert(edge_count == 32);
  assert(edges[31].page == 0x01u && edges[31].usage == 0x90u && !edges[31].down);
  assert(full_hat_state.hat_dir_mask == 0u);
  assert(full_hat_state.pressed_mask != 0u);
  assert(decode_button_report_ex(full_hat_layout, full_hat_state,
                                 std::string_view("\x00\x00\x00\x00\x08", 5),
                                 edges, edge_count, &scroll));
  assert(edge_count == 1 && edges[0].page == 0x0cu && edges[0].usage == 0x4fu && !edges[0].down);
  assert(full_hat_state.pressed_mask == 0u);
  assert(decode_button_report_ex(full_hat_layout, full_hat_state,
                                 std::string_view("\x00\x00\x00\x00\x08", 5),
                                 edges, edge_count, &scroll));
  assert(edge_count == 0);
  assert(decode_button_report_ex(full_hat_layout, full_hat_state,
                                 std::string_view("\x00\x00\x00\x80\x00", 5),
                                 edges, edge_count, &scroll));
  assert(edge_count == 2);
  assert(decode_button_report_ex(full_hat_layout, full_hat_state,
                                 std::string_view("\xff\xff\xff\x7f\x08", 5),
                                 edges, edge_count, &scroll));
  assert(edge_count == 32);
  assert(edges[0].page == 0x0cu && edges[0].usage == 0x4fu && !edges[0].down);
  assert(edges[31].page == 0x01u && edges[31].usage == 0x90u && !edges[31].down);
  assert(full_hat_state.hat_dir_mask == 0u);
  assert(decode_button_report_ex(full_hat_layout, full_hat_state,
                                 std::string_view("\xff\xff\xff\x7f\x08", 5),
                                 edges, edge_count, &scroll));
  assert(edge_count == 1 && edges[0].page == 0x0cu && edges[0].usage == 0x4eu && edges[0].down);
  assert(decode_button_report_ex(full_hat_layout, full_hat_state,
                                 std::string_view("\xff\xff\xff\x7f\x08", 5),
                                 edges, edge_count, &scroll));
  assert(edge_count == 0);

  static constexpr uint8_t split_full_hat_ctrl[] = {
      0x05, 0x01, 0x09, 0x08, 0xa1, 0x01,
      0x85, 0x01,
      0x05, 0x01, 0x09, 0x39, 0x15, 0x00, 0x25, 0x07, 0x75, 0x04, 0x95, 0x01, 0x81, 0x42,
      0x75, 0x04, 0x95, 0x01, 0x81, 0x03,
      0x05, 0x0c, 0x19, 0x30, 0x29, 0x4f, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x20, 0x81, 0x02,
      0x85, 0x02,
      0x05, 0x01, 0x09, 0x31, 0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
      0xc0,
  };
  ButtonLayout split_full_layout{};
  assert(parse_button_descriptor(
      std::string_view(reinterpret_cast<const char*>(split_full_hat_ctrl),
                       sizeof split_full_hat_ctrl),
      &split_full_layout));
  ButtonState split_full_state{};
  assert(decode_button_report_ex(split_full_layout, split_full_state,
                                 std::string_view("\x01\x00\x00\x00\x00\x00", 6),
                                 edges, edge_count, &scroll));
  assert(edge_count == 1 && edges[0].page == 0x01u && edges[0].usage == 0x90u && edges[0].down);
  assert(decode_button_report_ex(split_full_layout, split_full_state,
                                 std::string_view("\x01\x08\xff\xff\xff\xff", 6),
                                 edges, edge_count, &scroll));
  assert(edge_count == 32);
  assert(edges[31].page == 0x01u && edges[31].usage == 0x90u && !edges[31].down);
  assert(split_full_state.hat_dir_mask == 0u);
  assert(decode_button_report_ex(split_full_layout, split_full_state,
                                 std::string_view("\x02\x81", 2),
                                 edges, edge_count, &scroll));
  assert(edge_count == 1 && edges[0].page == 0x01u && edges[0].usage == 0x90u && edges[0].down);
  assert(decode_button_report_ex(split_full_layout, split_full_state,
                                 std::string_view("\x02\x00", 2),
                                 edges, edge_count, &scroll));
  assert(edge_count == 1 && edges[0].page == 0x01u && edges[0].usage == 0x90u && !edges[0].down);
  assert(split_full_state.hat_dir_mask == 0u && split_full_state.axis_dir_mask == 0u);

  static constexpr uint8_t btn33_ctrl[] = {
      0x05, 0x01, 0x09, 0x08, 0xa1, 0x01,
      0x05, 0x0c, 0x19, 0x30, 0x29, 0x50, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x21, 0x81, 0x02,
      0x75, 0x07, 0x95, 0x01, 0x81, 0x03,
      0xc0,
  };
  ButtonLayout btn33_layout{};
  assert(parse_button_descriptor(
      std::string_view(reinterpret_cast<const char*>(btn33_ctrl), sizeof btn33_ctrl),
      &btn33_layout));
  ButtonState btn33_state{};
  assert(decode_button_report_ex(btn33_layout, btn33_state,
                                 std::string_view("\xff\xff\xff\xff\x00", 5),
                                 edges, edge_count, &scroll));
  assert(edge_count == 32);
  assert(decode_button_report_ex(btn33_layout, btn33_state,
                                 std::string_view("\xff\xff\xff\xff\x01", 5),
                                 edges, edge_count, &scroll));
  assert(edge_count == 1 && edges[0].page == 0x0cu && edges[0].usage == 0x50u && edges[0].down);
  assert(decode_button_report_ex(btn33_layout, btn33_state,
                                 std::string_view("\x00\x00\x00\x00\x00", 5),
                                 edges, edge_count, &scroll));
  assert(edge_count == 32);
  assert((btn33_state.pressed_mask & (1ull << 32)) != 0u);
  assert((btn33_state.pending_release_mask & (1ull << 32)) != 0u);
  assert(decode_button_report_ex(btn33_layout, btn33_state,
                                 std::string_view("\x00\x00\x00\x00\x01", 5),
                                 edges, edge_count, &scroll));
  assert(edge_count == 2);
  assert(edges[0].page == 0x0cu && edges[0].usage == 0x50u && !edges[0].down);
  assert(edges[1].page == 0x0cu && edges[1].usage == 0x50u && edges[1].down);
  assert(btn33_state.pressed_mask == (1ull << 32) && btn33_state.pending_release_mask == 0u);
  assert(decode_button_report_ex(btn33_layout, btn33_state,
                                 std::string_view("\xff\xff\xff\xff\x01", 5),
                                 edges, edge_count, &scroll));
  assert(edge_count == 32);
  assert(decode_button_report_ex(btn33_layout, btn33_state,
                                 std::string_view("\x00\x00\x00\x00\x00", 5),
                                 edges, edge_count, &scroll));
  assert(edge_count == 32 && (btn33_state.pending_release_mask & (1ull << 32)) != 0u);
  assert(decode_button_report_ex(btn33_layout, btn33_state,
                                 std::string_view("\xff\xff\xff\xff\x01", 5),
                                 edges, edge_count, &scroll));
  assert(edge_count == 32);
  assert(edges[0].page == 0x0cu && edges[0].usage == 0x50u && !edges[0].down);
  assert(btn33_state.pending_release_mask == 0u);
  assert(decode_button_report_ex(btn33_layout, btn33_state,
                                 std::string_view("\xff\xff\xff\xff\x01", 5),
                                 edges, edge_count, &scroll));
  assert(edge_count == 2);
  assert(edges[0].page == 0x0cu && edges[0].usage == 0x4fu && edges[0].down);
  assert(edges[1].page == 0x0cu && edges[1].usage == 0x50u && edges[1].down);

  puts("CarPlay touchscreen + buttons/dial: HID layout, reports and bounds passed");
}
