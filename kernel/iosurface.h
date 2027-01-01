// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace idroid::iosurface {

struct Plane {
  uint64_t width, height, offset, bytes_per_row, size;
  uint16_t bytes_per_element;
  uint8_t element_width, element_height;
  uint64_t base = 0;
  bool has_base = false;
  bool has_offset = false;
  uint32_t ext_left = 0, ext_right = 0, ext_top = 0, ext_bottom = 0;
};

struct Props {
  uint64_t width, height, bytes_per_row, alloc_size;
  uint32_t pixel_format, plane_count, cache_mode;
  uint16_t bytes_per_element;
  uint8_t element_width, element_height;
  Plane planes[4];
  uint64_t offset = 0;
  uint8_t matrix = 0;
};

bool layout(Props& p);

constexpr uint64_t kBulkAttachments = 0x84;
void set_bulk_attachments(uint8_t* at, const uint8_t* from, uint64_t have, uint64_t changed);

void init();
void reset();
void before_fork();
void after_fork(bool child);
void reset_after_fork();
void finish_fork_cleanup();
void port_gone(uint32_t id);

int32_t event_token(uint32_t id, bool exporting, std::span<const uint64_t> in, std::span<uint64_t> out);
uint64_t event_name(uint32_t id);

void process_gone(int32_t pid);

int32_t method(uint32_t selector, const std::vector<uint64_t>& in, const std::string& struct_in,
               const Props* props, std::vector<uint64_t>& out, std::vector<uint8_t>& struct_out);

uint64_t trap(uint32_t index, const uint64_t* p);

bool hold(uint32_t id, Props* layout, void** base);
void unhold(uint32_t id);

bool pages_for_gpu(uint32_t id, uint64_t base, uint64_t length, uint64_t* at, uint64_t* pages_length,
                   bool* may_defer = nullptr);
void registration_done(uint32_t id, uint64_t unconfirmed_client);
bool ram_pixels(uint32_t id, uint64_t base, uint64_t length, uint64_t* at);
bool keep(uint32_t id);
void let_go(uint32_t id);

bool retain_texture_token(uint32_t id, bool exporting);
void release_texture_token(uint32_t id);
void cpu_reads(uint32_t id);
void cpu_writes(uint32_t id);

}
