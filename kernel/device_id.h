// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

namespace idroid::device_id {

struct Data {
  char serial[33] = {};
  char mlb[33] = {};
  char uuid_str[37] = {};
  uint8_t uuid_bytes[16] = {};
  uint64_t ecid = 0;
  uint8_t mac_wifi[6] = {};
  uint8_t mac_bt[6] = {};
  uint8_t mac_eth[6] = {};
};






void init(bool* created = nullptr);





bool sync_mobilegestalt_cache(const char* root);


void reset_for_test();


bool active();




bool read_failed();

const Data& get();
const char* serial(bool is_mac = false, bool is_pad = false);
const char* mlb();
const char* uuid_str(bool is_mac = false);
const uint8_t* uuid_bytes(bool is_mac = false);
uint64_t ecid();
const uint8_t* mac_wifi();
const uint8_t* mac_bt();
const uint8_t* mac_eth();


bool parse(const char* text, size_t len, Data* out);
bool format(const Data& id, char* out, size_t cap);
bool generate(Data* out);

}
