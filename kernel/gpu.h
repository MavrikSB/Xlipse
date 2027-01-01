// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "gpu_link.h"

namespace idroid::gpu {

inline constexpr char kServiceClass[] = "IOAcceleratorES";
inline constexpr uint32_t kBundleClient = 0x52474658;

bool use_record(const char* host_path);
bool use_host(const char* socket_path);
bool present();
bool pci_ids(uint32_t* vendor_id, uint32_t* device_id);
bool has_host();
bool is_host_pidfd(int fd);
bool is_internal_fd(int fd);
void allow_only(const char* program);
bool restricted();
void keep_from(const char* program);
bool kept_from_here();
bool kept_from(const char* program);

int32_t open(uint32_t type);
void close(uint32_t type);
void reset();
void before_fork();
void after_fork(bool child);
void reset_after_fork();

bool handle_pool_write_fault(int sig, int si_code, uint64_t pc, uint64_t addr);
bool prepare_write(uint64_t addr, uint64_t len);
bool is_watched_writable(uint64_t lo, uint64_t hi);
uint64_t first_protected(uint64_t lo, uint64_t hi);
void on_protect(uint64_t addr, uint64_t len, int new_prot);
void on_unmap(uint64_t addr, uint64_t len);

int32_t method(uint32_t type, uint32_t selector, std::span<const uint64_t> in,
               const std::string& struct_in, uint64_t struct_out_max, std::span<uint64_t> out,
               std::vector<uint8_t>& struct_out);
int32_t trap(uint32_t type, uint32_t index, const uint64_t* args);

inline constexpr uint32_t kEventExport = 10, kEventImport = 11;
inline constexpr uint32_t kEventClient = 0x52475345;
inline constexpr uint64_t kEventPortTag = 1ull << 63;

uint64_t event_port_open();
int32_t event_method(uint64_t name, uint32_t selector, std::span<const uint64_t> in,
                     std::span<uint64_t> out);
void event_port_gone(uint64_t name);

bool event_wait(uint64_t name, uint64_t value, uint32_t timeout_ms);
void event_signal(uint64_t name, uint64_t value);
bool present_surface(uint32_t surface, bool* copied = nullptr, uint64_t since_ns = 0, uint64_t period_ns = 0,
                     uint32_t swap = 0, uint64_t not_before_ns = 0, bool* hidden = nullptr,
                     bool pace_hidden = false);
using Shown = gpulink::Shown;
int shown(int* link, Shown* out, int max, uint32_t timeout_ms, unsigned feedback);
bool frame_thread(bool compositor = false, bool launch = false);

bool color_matrix(const float m[9], uint64_t generation = 0);

gpulink::SwapResult swap_surface(uint32_t surface, uint64_t since_ns, uint64_t period_ns,
                                 uint64_t wait_name, uint64_t wait_value, uint32_t timeout_ms,
                                 uint64_t signal_name, uint64_t signal_value, uint32_t swap = 0,
                                 uint64_t not_before_ns = 0, bool* hidden = nullptr);

bool surface_ram(int* fd, uint64_t* size, bool* polling = nullptr);
void surface_lock(uint32_t id, bool read_only);
void surface_publish(uint32_t id);
bool surface_gone(uint32_t id);
bool surface_client_gone(uint64_t client);
uint32_t released_surfaces(std::span<const uint32_t> ids);
uint32_t surface_row_alignment();
struct SurfacePlaneLayout {
  uint32_t alignment;
  uint32_t size_alignment;
  uint32_t rt_tile_bytes;
  uint32_t rt_header_bytes;
};
SurfacePlaneLayout surface_plane_layout();
void write_corevideo_alignment();

}
