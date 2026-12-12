// SPDX-License-Identifier: GPL-3.0-or-later

#include <cstdio>
#include <cstring>

#include "../../kernel/macho.h"

using namespace idroid;

static int failures;

static void expect(bool got, bool want, const char* what) {
  if (got != want) {
    fprintf(stderr, "FAIL %s: %d, want %d\n", what, got, want);
    ++failures;
  } else {
    printf("ok %s\n", what);
  }
}

static void put32(uint8_t* p, uint32_t v) { memcpy(p, &v, 4); }

int main() {
  uint8_t hdr[macho::kHeaderSize] = {};
  put32(hdr + 0, macho::kMagic64);
  put32(hdr + 4, macho::kCpuTypeArm64);
  put32(hdr + 8, 2);
  put32(hdr + 12, 2 );
  put32(hdr + 16, 2);
  put32(hdr + 20, 88);
  put32(hdr + 24, 0x00200085);
  macho::Header h = macho::parse_header(hdr);
  expect(h.magic == macho::kMagic64, true, "header magic");
  expect(h.cputype == macho::kCpuTypeArm64, true, "header cputype");
  expect(h.cpusubtype == 2, true, "header cpusubtype");
  expect(h.filetype == 2, true, "header filetype");
  expect(h.ncmds == 2, true, "header ncmds");
  expect(h.sizeofcmds == 88, true, "header sizeofcmds");
  expect(h.flags == 0x00200085, true, "header flags");

  expect(macho::commands_in_file(0, macho::kHeaderSize), true, "empty table in file");
  expect(macho::commands_in_file(88, macho::kHeaderSize + 88), true, "table ends at file end");
  expect(macho::commands_in_file(88, macho::kHeaderSize + 87), false, "table past file end");
  expect(macho::commands_in_file(0, macho::kHeaderSize - 1), false, "no room for the header");

  uint8_t cmds[88] = {};
  put32(cmds + 0, 0x19);
  put32(cmds + 4, 72);
  put32(cmds + 72, 0x5);
  put32(cmds + 76, 16);
  uint32_t cmd = 0, size;

  size = macho::command_at(cmds, sizeof cmds, 0, &cmd);
  expect(size == 72 && cmd == 0x19, true, "first command");
  size = macho::command_at(cmds, sizeof cmds, 72, &cmd);
  expect(size == 16 && cmd == 0x5, true, "second command");
  size = macho::command_at(cmds, sizeof cmds, 88, &cmd);
  expect(size == 0, true, "no command at the table end");
  size = macho::command_at(cmds, sizeof cmds, 89, &cmd);
  expect(size == 0, true, "no command past the table end");

  put32(cmds + 76, 0);
  expect(macho::command_at(cmds, sizeof cmds, 72, &cmd) == 0, true, "zero cmdsize");
  put32(cmds + 76, 4);
  expect(macho::command_at(cmds, sizeof cmds, 72, &cmd) == 0, true, "cmdsize below a header");
  put32(cmds + 76, 17);
  expect(macho::command_at(cmds, sizeof cmds, 72, &cmd) == 0, true, "cmdsize past the table end");
  put32(cmds + 76, 16);
  expect(macho::command_at(cmds, sizeof cmds, 72, &cmd) == 16, true, "cmdsize to the table end");
  put32(cmds + 76, 0xFFFFFFF8u);
  expect(macho::command_at(cmds, sizeof cmds, 72, &cmd) == 0, true, "cmdsize that wraps");

  expect(macho::command_at(cmds, 4, 0, &cmd) == 0, true, "table below a command header");

  if (failures) {
    fprintf(stderr, "machotest: %d failed\n", failures);
    return 1;
  }
  printf("machotest: all ok\n");
  return 0;
}
