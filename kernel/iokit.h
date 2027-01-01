// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <string>

#include "mig.h"

namespace idroid::iokit {

void init_input();

void release_process(int32_t pid);

extern uint32_t g_panel_width;
extern uint32_t g_panel_height;
extern uint32_t g_panel_ppi;
extern int g_touch_rotate;
extern int g_glass_lead_us;
extern bool g_frame_pace;
extern bool g_adaptive_phase;
extern bool g_dynamic_island;
bool has_dynamic_island();

bool serve(mig::Kobj kind, const mig::Request& rq, mig::ReplySpec& out);

bool disk_node(const char* name, bool* raw, uint32_t* rdev);

const char* boot_volume_uuid();

bool apfs_volume(const char* bsd, std::string* name, std::string* uuid);

uint64_t user_client_trap(const uint64_t* a);

void init();

void reset_after_fork();
void forget_credentials();

void init_panel_power();

void set_serial(const char* serial);

struct GpuBusyState {
  uint64_t last_ns;
  uint64_t last_valid_ns;
  uint64_t last_util;
  uint8_t has_sample;
  uint8_t has_valid;
};

uint64_t sample_gpu_utilization(GpuBusyState& state, uint64_t now_ns, bool allow_sample,
                                bool (*read_sample)(char* buf, size_t size, void* ctx),
                                void* ctx);

}
