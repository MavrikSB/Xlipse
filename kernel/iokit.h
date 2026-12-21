// SPDX-License-Identifier: GPL-3.0-or-later




#pragma once
#include "mig.h"

namespace idroid::iokit {


void init_input();



extern uint32_t g_panel_width;
extern uint32_t g_panel_height;
extern uint32_t g_panel_ppi;
extern int g_touch_rotate;



extern int g_glass_lead_us;


extern bool g_frame_pace;
extern bool g_adaptive_phase;



extern bool g_dynamic_island;



bool serve(mig::Kobj kind, const mig::Request& rq, mig::ReplySpec& out);



bool disk_node(const char* name, bool* raw, uint32_t* rdev);



const char* boot_volume_uuid();


uint64_t user_client_trap(const uint64_t* a);



void init();


void reset_after_fork();


void init_panel_power();



void set_serial(const char* serial);

}
