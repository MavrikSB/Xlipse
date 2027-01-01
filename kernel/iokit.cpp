// SPDX-License-Identifier: GPL-3.0-or-later

#include "identity.h"
#include "iokit.h"

#include <sys/mman.h>
#include <sys/random.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/xattr.h>
#include <ctime>
#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "aks.h"
#include "acm.h"
#include "acm_password.h"
#include "amfi.h"
#include "backlight.h"
#include "battery.h"
#include "bluetooth.h"
#include "carplay_touch.h"
#include "commpage.h"
#include "device_id.h"
#include "frame_pace.h"
#include "frame_phase.h"
#include "gen/island_phones.inc"
#include "gpu.h"
#include "home_cores.h"
#include "hostlink.h"
#include "iokit_package.h"
#include "iosurface.h"
#include "ipc.h"
#include "lock.h"
#include "log.h"
#include "object_list.h"
#include "open_guard.h"
#include "path.h"
#include "proc.h"
#include "scaler.h"
#include "shm.h"
#include "signals.h"
#include "trap.h"
#include "vm.h"
#include "wifi.h"

namespace idroid { extern char g_exe_path[1024]; }

namespace idroid::iokit {

uint32_t g_panel_width = 0;
uint32_t g_panel_height = 0;
uint32_t g_panel_ppi = 0;
int g_touch_rotate = 0;
int g_glass_lead_us = -1;
bool g_frame_pace = true;
bool g_adaptive_phase = false;
bool g_dynamic_island = false;

namespace {
std::atomic<bool>* g_panel_on;
std::atomic<uint32_t>* g_tv_color_mode;
std::atomic<uint32_t>* g_tv_timing_mode;
bool is_apple_tv() { return identity::tv() && !identity::homeview(); }
}

void init_panel_power() {
  g_panel_on = new (shm::alloc(sizeof(*g_panel_on))) std::atomic<bool>(true);
  g_tv_color_mode = new (shm::alloc(sizeof(*g_tv_color_mode))) std::atomic<uint32_t>(2);
  g_tv_timing_mode = new (shm::alloc(sizeof(*g_tv_timing_mode))) std::atomic<uint32_t>(1);
}

namespace {

bool said_before(uint64_t key) {
  static std::atomic<uint64_t> seen[512];
  key |= 1;
  for (uint32_t k = 0; k < 8; ++k) {
    std::atomic<uint64_t>& slot = seen[(key + k) % 512];
    uint64_t have = slot.load(std::memory_order_relaxed);
    if (have == key) return true;
    if (!have && slot.compare_exchange_strong(have, key)) return false;
    if (have == key) return true;
  }
  return false;
}

using mig::Kobj;
using mig::ReplySpec;
using mig::Request;

constexpr int32_t kIOReturnError = static_cast<int32_t>(0xe00002bc);
constexpr int32_t kIOReturnBadArgument = static_cast<int32_t>(0xe00002c2);
constexpr int32_t kIOReturnUnsupported = static_cast<int32_t>(0xe00002c7);
constexpr int32_t kIOReturnNotFound = static_cast<int32_t>(0xe00002f0);
constexpr int32_t kIOReturnNoResources = static_cast<int32_t>(0xe00002be);
constexpr int32_t kIOReturnIPCError = static_cast<int32_t>(0xe00002bf);
constexpr int32_t kIOReturnNoDevice = static_cast<int32_t>(0xe00002c0);
constexpr int32_t kIOReturnExclusiveAccess = static_cast<int32_t>(0xe00002c5);
constexpr int32_t kIOReturnNoMemory = static_cast<int32_t>(0xe00002bd);
constexpr int32_t kIOReturnNoSpace = static_cast<int32_t>(0xe00002db);

#define kPanelWidth (g_panel_width ? g_panel_width : identity::get().panel_width)
#define kPanelHeight (g_panel_height ? g_panel_height : identity::get().panel_height)
#define kPanelPpi (g_panel_ppi ? g_panel_ppi : identity::get().panel_ppi)

struct DictEntry;

struct Value {
  enum T : uint8_t { kNone, kDict, kArray, kSet, kNumber, kString, kData, kBool } t = kNone;
  uint64_t num = 0;
  uint32_t bits = 64;
  bool b = false;
  std::string s;
  std::vector<DictEntry> dict;
  std::vector<Value> arr;

  const Value* get(const char* key) const;

  bool is_float() const { return bits == 63 || bits == 31; }

  double real() const {
    if (is_float()) {
      double d;
      memcpy(&d, &num, 8);
      return d;
    }
    return static_cast<double>(static_cast<int64_t>(num));
  }

  uint64_t integer() const {
    if (!is_float()) return num;
    double d = real();
    return d > -9.2e18 && d < 9.2e18 ? static_cast<uint64_t>(static_cast<int64_t>(d)) : UINT64_MAX;
  }
};

struct DictEntry {
  std::string first;
  Value second;
};

inline const Value* Value::get(const char* key) const {
  for (const auto& kv : dict)
    if (kv.first == key) return &kv.second;
  return nullptr;
}

bool equal(const Value& a, const Value& b) {
  if (a.t != b.t) {
    auto bytes = [](const Value& v, std::string* out) {
      if (v.t == Value::kString) { *out = v.s; return true; }
      if (v.t == Value::kData) {
        *out = v.s;
        while (!out->empty() && out->back() == 0) out->pop_back();
        return true;
      }
      return false;
    };
    std::string x, y;
    return bytes(a, &x) && bytes(b, &y) && x == y;
  }
  switch (a.t) {
    case Value::kNumber: return a.is_float() || b.is_float() ? a.real() == b.real() : a.num == b.num;
    case Value::kBool: return a.b == b.b;
    case Value::kString: case Value::kData: return a.s == b.s;
    case Value::kArray: case Value::kSet:
      if (a.arr.size() != b.arr.size()) return false;
      for (size_t i = 0; i < a.arr.size(); ++i)
        if (!equal(a.arr[i], b.arr[i])) return false;
      return true;
    case Value::kDict:
      if (a.dict.size() != b.dict.size()) return false;
      for (const auto& kv : a.dict) {
        const Value* o = b.get(kv.first.c_str());
        if (!o || !equal(kv.second, *o)) return false;
      }
      return true;
    default: return true;
  }
}

class BinParser {
 public:
  BinParser(const uint8_t* p, size_t n) : p_(p), n_(n) {}
  bool parse(Value* out) {
    if (n_ < 4 || (p_[0] != 0xd3 && p_[0] != 0xd4)) return false;
    pos_ = 4;
    bool end;
    return one(out, &end);
  }

 private:
  bool word(uint32_t* w) {
    if (pos_ + 4 > n_) return false;
    memcpy(w, p_ + pos_, 4);
    pos_ += 4;
    return true;
  }
  bool one(Value* v, bool* end, int depth = 0) {
    if (depth > 64) return false;
    uint32_t key;
    if (!word(&key)) return false;
    uint32_t type = key & 0x7F000000u, len = key & 0x00FFFFFFu;
    *end = key & 0x80000000u;
    size_t padded = (len + 3) & ~3u;
    size_t my_index = objs_.size();
    objs_.emplace_back();
    switch (type) {
      case 0x01000000: case 0x02000000: case 0x03000000: {
        v->t = type == 0x01000000 ? Value::kDict : type == 0x02000000 ? Value::kArray : Value::kSet;
        bool e = len == 0;
        while (!e) {
          if (v->t == Value::kDict) {
            Value k;
            bool ke;
            if (!one(&k, &ke, depth + 1)) return false;
            Value val;
            if (!one(&val, &e, depth + 1)) return false;
            std::string ks = k.s;
            if (k.t == Value::kString && !ks.empty() && ks.back() == 0) ks.pop_back();
            v->dict.emplace_back(ks, std::move(val));
          } else {
            Value val;
            if (!one(&val, &e, depth + 1)) return false;
            v->arr.push_back(std::move(val));
          }
        }
        break;
      }
      case 0x04000000:
        if (pos_ + 8 > n_) return false;
        v->t = Value::kNumber;
        v->bits = len;
        memcpy(&v->num, p_ + pos_, 8);
        pos_ += 8;
        break;
      case 0x08000000:
        if (pos_ + padded > n_) return false;
        v->t = Value::kString;
        v->s.assign(reinterpret_cast<const char*>(p_ + pos_), len ? len - 1 : 0);
        pos_ += padded;
        break;
      case 0x09000000:
      case 0x0A000000:
        if (pos_ + padded > n_) return false;
        v->t = type == 0x09000000 ? Value::kString : Value::kData;
        v->s.assign(reinterpret_cast<const char*>(p_ + pos_), len);
        pos_ += padded;
        break;
      case 0x0B000000:
        v->t = Value::kBool;
        v->b = len != 0;
        break;
      case 0x0C000000:
        if (len >= my_index) return false;
        *v = objs_[len];
        objs_.pop_back();
        return true;
      default:
        return false;
    }
    objs_[my_index] = *v;
    return true;
  }
  const uint8_t* p_;
  size_t n_, pos_ = 0;
  std::vector<Value> objs_;
};

void ser(std::vector<uint8_t>& o, const Value& v, bool last) {
  auto word = [&](uint32_t w) { o.insert(o.end(), reinterpret_cast<uint8_t*>(&w), reinterpret_cast<uint8_t*>(&w) + 4); };
  auto bytes = [&](const void* p, size_t n) {
    o.insert(o.end(), static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + n);
    while (o.size() & 3) o.push_back(0);
  };
  uint32_t e = last ? 0x80000000u : 0;
  switch (v.t) {
    case Value::kDict: {
      word(0x01000000u | e | static_cast<uint32_t>(v.dict.size()));
      for (size_t i = 0; i < v.dict.size(); ++i) {
        word(0x08000000u | static_cast<uint32_t>(v.dict[i].first.size() + 1));
        bytes(v.dict[i].first.c_str(), v.dict[i].first.size() + 1);
        ser(o, v.dict[i].second, i + 1 == v.dict.size());
      }
      break;
    }
    case Value::kArray: case Value::kSet:
      word((v.t == Value::kArray ? 0x02000000u : 0x03000000u) | e | static_cast<uint32_t>(v.arr.size()));
      for (size_t i = 0; i < v.arr.size(); ++i) ser(o, v.arr[i], i + 1 == v.arr.size());
      break;
    case Value::kNumber:
      word(0x04000000u | e | v.bits);
      bytes(&v.num, 8);
      break;
    case Value::kString:
      word(0x09000000u | e | static_cast<uint32_t>(v.s.size()));
      bytes(v.s.data(), v.s.size());
      break;
    case Value::kData:
      word(0x0A000000u | e | static_cast<uint32_t>(v.s.size()));
      bytes(v.s.data(), v.s.size());
      break;
    case Value::kBool:
      word(0x0B000000u | e | (v.b ? 1 : 0));
      break;
    default:
      word(0x0A000000u | e);
      break;
  }
}

std::vector<uint8_t> serialize(const Value& v) {
  std::vector<uint8_t> o = {0xd3, 0, 0, 0};
  ser(o, v, true);
  return o;
}

void xml(std::string& o, const Value& v) {
  auto esc = [&](const std::string& s) {
    for (char ch : s) {
      if (ch == '<') o += "&lt;";
      else if (ch == '>') o += "&gt;";
      else if (ch == '&') o += "&amp;";
      else o += ch;
    }
  };
  static const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  switch (v.t) {
    case Value::kDict:
      o += "<dict>";
      for (const auto& kv : v.dict) {
        o += "<key>";
        esc(kv.first);
        o += "</key>";
        xml(o, kv.second);
      }
      o += "</dict>";
      break;
    case Value::kArray: case Value::kSet:
      o += v.t == Value::kArray ? "<array>" : "<set>";
      for (const auto& x : v.arr) xml(o, x);
      o += v.t == Value::kArray ? "</array>" : "</set>";
      break;
    case Value::kNumber: {
      char b[64];
      snprintf(b, sizeof b, "<integer size=\"%u\">0x%llx</integer>", v.bits, (unsigned long long)v.num);
      o += b;
      break;
    }
    case Value::kString: o += "<string>"; esc(v.s); o += "</string>"; break;
    case Value::kBool: o += v.b ? "<true/>" : "<false/>"; break;
    case Value::kData: {
      o += "<data>";
      const auto* d = reinterpret_cast<const uint8_t*>(v.s.data());
      size_t n = v.s.size();
      for (size_t i = 0; i < n; i += 3) {
        uint32_t x = d[i] << 16 | (i + 1 < n ? d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
        o += kB64[(x >> 18) & 63];
        o += kB64[(x >> 12) & 63];
        o += i + 1 < n ? kB64[(x >> 6) & 63] : '=';
        o += i + 2 < n ? kB64[x & 63] : '=';
      }
      o += "</data>";
      break;
    }
    default: break;
  }
}

class XmlParser {
 public:
  explicit XmlParser(const std::string& s, bool surface) : s_(s), surface_(surface) {}
  bool parse(Value* v) { skip(); return value(v); }

 private:
  void skip() { while (p_ < s_.size() && (s_[p_] == ' ' || s_[p_] == '\n' || s_[p_] == '\t' || s_[p_] == '\r')) ++p_; }
  bool tag(std::string* name, bool* close, bool* empty, std::string_view* integer_id = nullptr) {
    skip();
    if (p_ >= s_.size() || s_[p_] != '<') return false;
    size_t e = s_.find('>', p_);
    if (e == std::string::npos) return false;
    std::string_view t(s_.data() + p_ + 1, e - p_ - 1);
    p_ = e + 1;
    *close = !t.empty() && t[0] == '/';
    *empty = !t.empty() && t.back() == '/';
    if (*close && *empty) return false;
    if (*close) t.remove_prefix(1);
    if (*empty) t.remove_suffix(1);
    size_t sp = t.find_first_of(" \t\r\n");
    *name = t.substr(0, sp);
    if (integer_id && *name == "integer" && sp != std::string::npos) {
      auto attrs = t.substr(sp);
      while ((sp = attrs.find_first_not_of(" \t\r\n")) != attrs.npos) {
        attrs.remove_prefix(sp);
        size_t end = attrs.find_first_of(" \t\r\n");
        auto attr = attrs.substr(0, end);
        attrs.remove_prefix(attr.size());
        size_t eq = attr.find('=');
        auto key = attr.substr(0, eq);
        if (key == "ID" || key == "IDREF") {
          if (eq == attr.npos) return false;
          auto quoted = attr.substr(eq + 1);
          if (quoted.size() < 3 || (quoted.front() != '"' && quoted.front() != '\'') ||
              quoted.back() != quoted.front()) return false;
          auto id = quoted.substr(1, quoted.size() - 2);
          if (!integer_id->empty() || *empty != (key == "IDREF") ||
              id.find_first_not_of("0123456789") != id.npos) return false;
          *integer_id = id;
        }
      }
    }
    return true;
  }
  std::string text() {
    size_t e = s_.find('<', p_);
    if (e == std::string::npos) {
      std::string t = s_.substr(p_);
      p_ = s_.size();
      return t;
    }
    std::string t = s_.substr(p_, e - p_);
    p_ = e;
    std::string r;
    for (size_t i = 0; i < t.size(); ++i) {
      if (t[i] == '&') {
        if (!t.compare(i, 4, "&lt;")) { r += '<'; i += 3; continue; }
        if (!t.compare(i, 4, "&gt;")) { r += '>'; i += 3; continue; }
        if (!t.compare(i, 5, "&amp;")) { r += '&'; i += 4; continue; }
        if (!t.compare(i, 6, "&quot;")) { r += '"'; i += 5; continue; }
        if (!t.compare(i, 6, "&apos;")) { r += '\''; i += 5; continue; }
      }
      r += t[i];
    }
    return r;
  }
  bool value(Value* v, int depth = 0) {
    if (depth > 64) return false;
    std::string name;
    bool close, empty;
    std::string_view id;
    if (!tag(&name, &close, &empty, &id) || close) return false;
    if (empty && !id.empty()) {
      auto it = integers_.find(id);
      if (it == integers_.end()) return false;
      v->t = Value::kNumber;
      v->num = it->second;
      return true;
    }
    if (name == "true" || name == "false") {
      if (!empty) {
        std::string n2;
        bool c2, e2;
        if (!tag(&n2, &c2, &e2) || !c2 || n2 != name) return false;
      }
      v->t = Value::kBool;
      v->b = name == "true";
      return true;
    }
    if (name == "dict" || name == "array" || name == "set") {
      v->t = name == "dict" ? Value::kDict : name == "array" ? Value::kArray : Value::kSet;
      if (empty) return true;
      while (true) {
        size_t save = p_;
        std::string n2;
        bool c2, e2;
        if (!tag(&n2, &c2, &e2)) return false;
        if (c2) return n2 == name;
        if (v->t == Value::kDict) {
          if (n2 != "key" || e2) return false;
          std::string k = text();
          if (!tag(&n2, &c2, &e2) || !c2 || n2 != "key") return false;
          Value val;
          if (!value(&val, depth + 1)) return false;
          v->dict.emplace_back(k, std::move(val));
        } else {
          p_ = save;
          Value val;
          if (!value(&val, depth + 1)) return false;
          v->arr.push_back(std::move(val));
        }
      }
    }
    std::string t = empty ? std::string() : text();
    if (!empty) {
      std::string n2;
      bool c2, e2;
      if (!tag(&n2, &c2, &e2) || !c2 || n2 != name) return false;
    }
    if (name == "string") { v->t = Value::kString; v->s = t; return true; }
    if (name == "integer") {
      if (t.empty()) return false;
      char* end = nullptr;
      errno = 0;
      const uint64_t num = strtoull(t.c_str(), &end, 0);
      if (end == t.c_str() || errno == ERANGE ||
          t.find_first_not_of(" \t\r\n", static_cast<size_t>(end - t.c_str())) != std::string::npos)
        return false;
      v->t = Value::kNumber;
      v->num = num;
      return id.empty() || integers_.emplace(id, num).second;
    }
    if (surface_ && name == "real") {
      char* end;
      const double number = strtod(t.c_str(), &end);
      if (end == t.c_str() || t.find_first_not_of(" \t\r\n", end - t.c_str()) != std::string::npos)
        return false;
      v->t = Value::kNumber;
      v->bits = 63;
      memcpy(&v->num, &number, sizeof number);
      return true;
    }
    if (name == "data") {
      v->t = Value::kData;
      uint32_t acc = 0;
      int nbits = 0;
      for (char ch : t) {
        const char* k = strchr("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/", ch);
        if (!k || !ch) continue;
        acc = acc << 6 | static_cast<uint32_t>(k - "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/");
        nbits += 6;
        if (nbits >= 8) { nbits -= 8; v->s += static_cast<char>((acc >> nbits) & 0xFF); }
      }
      return true;
    }
    v->t = Value::kString;
    v->s = t;
    return true;
  }
  const std::string& s_;
  std::map<std::string_view, uint64_t> integers_;
  const bool surface_;
  size_t p_ = 0;
};

struct Node {
  std::string name, cls;
  std::vector<std::string> chain;
  uint64_t id = 0;
  int planes = 0;
  Value props;
  int parent = -1;
  int keyboard = -1;
  int mouse = -1;
  int gamepad = -1;
  bool car_touch = false;
  bool car_controls = false;
  bool user_pointer = false;
  bool hotplug() const {
    return car_touch || car_controls || user_pointer || keyboard >= 0 || mouse >= 0 || gamepad >= 0;
  }
  std::vector<int> children;
  std::string socket;
};

std::vector<Node> g_nodes;
int g_dt_root = -1;
int g_battery = -1;
std::atomic<bool> g_loaded{false};
bool g_native_island = false;
Lock g_load_lock;
constexpr uint32_t kUsagePageGenericDesktop = 0x01, kUsageGamepad = 0x05, kUsageKeyboard = 0x06;
constexpr uint32_t kUsagePageKeyboard = 0x07, kUsageKeyboardPower = 0x66;
int hid_node_of(uint32_t page, uint32_t usage);
struct InputSlot {
  int node = -1, source = -1;
  std::deque<hostlink::Input> pending;
};
struct KeyboardSlot : InputSlot {
  uint32_t leds = 0;
  std::vector<uint32_t> held;
};
KeyboardSlot g_keyboards[hostlink::kKeyboards];
struct ButtonSlot : InputSlot {
  uint32_t buttons = 0;
};
ButtonSlot g_mice[hostlink::kMice];
enum PadCapability : uint32_t {
  kPadAccel = 2, kPadRGB = 16, kPadPaddles = 32, kPadPair = 64, kPadGyro = 128, kPadSurface = 256,
};
struct GamepadSlot : ButtonSlot {
  float axes[6] = {}, touch[4] = {};
  uint32_t contacts = 0, sequence = 0;
};
struct PadSettings {
  int color = -1;
  bool motion = true;
};
struct HidParams {
  static constexpr size_t kCount = 6;
  bool set[kCount];
  int64_t values[kCount];
};
constexpr const char* kHidAccelKeys[HidParams::kCount] = {
    "HIDTrackpadAcceleration",
    "HIDPointerAcceleration",
    "HIDMouseAcceleration",
    "HIDScrollAcceleration",
    "HIDTrackpadScrollAcceleration",
    "HIDMouseScrollAcceleration",
};
GamepadSlot g_gamepads[hostlink::kGamepads];

constexpr uint32_t kCarApproved = 2, kCarHasApproval = 4;
InputSlot g_car_touch, g_car_controls;
ButtonSlot g_user_pointer;
std::deque<carplay::TouchFrame> g_car_touch_pending;
std::deque<carplay::ControlEvent> g_car_controls_pending;
std::vector<uint32_t> g_car_controls_held;

InputSlot& input_slot(const Node& n) {
  if (n.car_touch) return g_car_touch;
  if (n.car_controls) return g_car_controls;
  if (n.user_pointer) return g_user_pointer;
  if (n.keyboard >= 0) return g_keyboards[n.keyboard];
  if (n.gamepad >= 0) return g_gamepads[n.gamepad];
  return g_mice[n.mouse];
}
struct InputRegistry {
  shm::Lock lock;
  hostlink::DeviceInfo car_touch;
  uint32_t car_generation = 0;
  hostlink::DeviceInfo car_controls;
  uint32_t car_controls_generation = 0;
  hostlink::DeviceInfo user_pointer;
  uint32_t user_pointer_generation = 0;
  hostlink::DeviceInfo keyboards[hostlink::kKeyboards], mice[hostlink::kMice];
  hostlink::DeviceInfo gamepads[hostlink::kGamepads];
  uint32_t pad_generation[hostlink::kGamepads]{};
  uint32_t keyboard_generation[hostlink::kKeyboards]{}, mouse_generation[hostlink::kMice]{};
  PadSettings settings[hostlink::kGamepads];
  HidParams hid_params;

  uint32_t& generation(const Node& n) {
    if (n.car_touch) return car_generation;
    if (n.car_controls) return car_controls_generation;
    if (n.user_pointer) return user_pointer_generation;
    if (n.gamepad >= 0) return pad_generation[n.gamepad];
    return n.mouse >= 0 ? mouse_generation[n.mouse] : keyboard_generation[n.keyboard];
  }

  hostlink::DeviceInfo& device(const Node& n) {
    if (n.car_touch) return car_touch;
    if (n.car_controls) return car_controls;
    if (n.user_pointer) return user_pointer;
    if (n.gamepad >= 0) return gamepads[n.gamepad];
    return n.mouse >= 0 ? mice[n.mouse] : keyboards[n.keyboard];
  }
};
InputRegistry* g_inputs;

bool published(const Node& n) {
  if (!n.planes) return false;
  if (n.cls == "AppleCamera" && n.name == "iDroidCamera" && !gpu::has_host()) return false;
  if (!n.hotplug()) return true;
  shm::Hold hold(g_inputs->lock);
  return g_inputs->device(n).flags & 1;
}

uint64_t object_data(int node) {
  const Node& n = g_nodes[node];
  if (!n.hotplug()) return node;
  shm::Hold hold(g_inputs->lock);
  return uint64_t(g_inputs->generation(n)) << 32 | node;
}

uint64_t registry_id(uint64_t data) {
  return g_nodes[uint32_t(data)].id + (data & 0xffffffff00000000ull);
}

bool current_input(const Node& n, uint32_t generation) {
  if (!n.hotplug()) return true;
  shm::Hold hold(g_inputs->lock);
  return (g_inputs->device(n).flags & 1) && g_inputs->generation(n) == generation;
}

char g_serial_override[64];
std::string g_default_serial;

int add_node(const Value& v, int parent) {
  int idx = static_cast<int>(g_nodes.size());
  g_nodes.emplace_back();
  Node n;
  if (const Value* x = v.get("name")) n.name = x->s;
  if (const Value* x = v.get("class")) n.cls = x->s;
  if (const Value* x = v.get("chain"))
    for (const auto& c : x->arr) n.chain.push_back(c.s);
  if (const Value* x = v.get("id")) n.id = x->num;
  if (const Value* x = v.get("planes")) n.planes = static_cast<int>(x->num);
  if (const Value* x = v.get("props")) n.props = *x;
  n.parent = parent;
  g_nodes[idx] = std::move(n);
  if (const Value* x = v.get("children"))
    for (const auto& c : x->arr) {
      const Value* name = c.get("name");
      if (name && name->s == "iDroidCamera") {
        const Value* cls = c.get("class");
        if (cls && cls->s == "AppleCamera" &&
            (!gpu::present() || gpu::kept_from("cameracaptured"))) continue;
      }
      int ci = add_node(c, idx);
      g_nodes[idx].children.push_back(ci);
    }
  if (g_nodes[idx].name == "device-tree" && g_dt_root < 0) g_dt_root = idx;
  return idx;
}

void add_credential_manager() {
  int parent = -1;
  uint64_t top = 0;
  for (size_t i = 0; i < g_nodes.size(); ++i) {
    if (g_nodes[i].cls == "AppleCredentialManager") return;
    if (parent < 0 && g_nodes[i].cls == "IOResources") parent = static_cast<int>(i);
    if (g_nodes[i].id > top) top = g_nodes[i].id;
  }
  if (parent < 0) return;
  auto str = [](const char* s) {
    Value v;
    v.t = Value::kString;
    v.s = s;
    return v;
  };
  Node n;
  n.name = n.cls = "AppleCredentialManager";
  n.chain = {"AppleCredentialManager", "IOService", "IORegistryEntry", "OSObject"};
  n.id = top + 1;
  n.planes = 1;
  n.props.t = Value::kDict;
  n.props.dict = {{"IOClass", str("AppleCredentialManager")},
                  {"IOProviderClass", str("IOResources")},
                  {"IOUserClientClass", str("AppleCredentialManagerUserClient")}};
  n.parent = parent;
  g_nodes[parent].children.push_back(static_cast<int>(g_nodes.size()));
  g_nodes.push_back(std::move(n));
}

std::vector<uint8_t> read_guest_file(const std::string& guest) {
  std::vector<uint8_t> data;
  char host[path::kMax];
  if (path::resolve(guest.c_str(), true, host)) return data;
  int fd;
  {
    Hold hold(trap::g_open_lock);
    fd = ::open(host, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return data;
    trap::g_pending_opens.push_back(fd);
  }
  constexpr size_t kLimit = 1 << 20;
  uint8_t part[4096];
  ssize_t n;
  while (data.size() < kLimit && (n = ::read(fd, part, sizeof part)) > 0) data.insert(data.end(), part, part + n);
  Hold hold(trap::g_open_lock);
  std::erase(trap::g_pending_opens, fd);
  ::close(fd);
  return data;
}

bool mac_admin_password(const std::string& password) {
  static const std::string kNode = "/private/var/db/dslocal/nodes/Default/";
  for (const std::string& user : acm::group_users(read_guest_file(kNode + "groups/admin.plist"))) {
    if (user.empty() || user[0] == '.' || user.find('/') != std::string::npos ||
        user.find('\0') != std::string::npos)
      continue;
    if (acm::record_matches(read_guest_file(kNode + "users/" + user + ".plist"), password)) return true;
  }
  return false;
}

struct MacCredentials {
  std::mutex lock;
  acm::Contexts contexts;
};
MacCredentials& mac_credentials() {
  static MacCredentials credentials;
  return credentials;
}

bool conforms(const Node& n, const std::string& cls);
bool accepting(const std::string& cls);

void add_package_services() {
  if (!proc::g_packages_enabled) return;
  char hp[path::kMax];
  if (path::resolve("/System/Library/Caches/idroid/package-services.bin", true, hp) != 0) return;
  int fd = open(hp, O_RDONLY | O_CLOEXEC);
  if (fd < 0) return;
  std::vector<uint8_t> buf;
  uint8_t tmp[16384];
  ssize_t r;
  while ((r = read(fd, tmp, sizeof tmp)) > 0 && buf.size() < (4u << 20)) buf.insert(buf.end(), tmp, tmp + r);
  close(fd);
  Value root;
  if (!BinParser(buf.data(), buf.size()).parse(&root)) {
    ILOG(kLoad, "IOKit: the packages' services cannot be read (%s)", hp);
    return;
  }
  const Value* services = root.get("services");
  if (!services) return;
  int parent = -1;
  uint64_t top = 0;
  for (size_t i = 0; i < g_nodes.size(); ++i) {
    if (parent < 0 && g_nodes[i].cls == "IOResources") parent = static_cast<int>(i);
    if (g_nodes[i].id > top) top = g_nodes[i].id;
  }
  if (parent < 0) return;
  for (const Value& v : services->arr) {
    const Value* cls = v.get("class");
    const Value* socket = v.get("socket");
    const Value* props = v.get("props");
    if (!cls || cls->s.empty() || !socket || socket->s.empty() || !props || props->t != Value::kDict) continue;
    bool taken = accepting(cls->s);
    for (size_t i = 0; i < g_nodes.size() && !taken; ++i) taken = conforms(g_nodes[i], cls->s);
    if (taken) {
      ILOG(kLoad, "IOKit: a package's service %s is left out: the system has that class", cls->s.c_str());
      continue;
    }
    Node n;
    n.name = n.cls = cls->s;
    n.chain = {cls->s, "IOService", "IORegistryEntry", "OSObject"};
    n.id = ++top;
    n.planes = 1;
    n.props = *props;
    n.socket = socket->s;
    n.parent = parent;
    g_nodes[parent].children.push_back(static_cast<int>(g_nodes.size()));
    g_nodes.push_back(std::move(n));
    ILOG(kLoad, "IOKit: a package's service %s (%s)", cls->s.c_str(), socket->s.c_str());
  }
}

void add_virtual_services() {
  int platform = -1;
  uint64_t top = 0;
  for (size_t i = 0; i < g_nodes.size(); ++i) {
    if (platform < 0 && g_nodes[i].cls == "AppleARMPE") platform = static_cast<int>(i);
    if (g_nodes[i].id > top) top = g_nodes[i].id;
  }
  if (platform < 0) return;
  if (g_dt_root >= 0 && identity::mac()) {
    auto data_cstr = [](const char* s) {
      Value v;
      v.t = Value::kData;
      v.s.assign(s, strlen(s) + 1);
      return v;
    };
    int rom_idx = -1;
    for (int c : g_nodes[g_dt_root].children) {
      if ((g_nodes[c].planes & 2) && (g_nodes[c].name == "rom" || g_nodes[c].name.rfind("rom@", 0) == 0)) {
        rom_idx = c;
        break;
      }
    }
    if (rom_idx < 0) {
      Node rom;
      rom.name = "rom";
      rom.cls = "IOPlatformDevice";
      rom.chain = {"IOPlatformDevice", "IOService", "IORegistryEntry", "OSObject"};
      rom.id = ++top;
      rom.planes = 2;
      rom.props.t = Value::kDict;
      rom.props.dict = {{"name", data_cstr("rom")}, {"version", data_cstr("iBoot-13822.81.2")}};
      rom.parent = g_dt_root;
      g_nodes[g_dt_root].children.push_back(static_cast<int>(g_nodes.size()));
      g_nodes.push_back(std::move(rom));
    } else if (!g_nodes[rom_idx].props.get("version")) {
      g_nodes[rom_idx].props.t = Value::kDict;
      g_nodes[rom_idx].props.dict.emplace_back("version", data_cstr("iBoot-13822.81.2"));
    }
  }
  auto publish = [&](Node n) {
    n.id = ++top;
    n.planes = 1;
    n.props.t = Value::kDict;
    n.parent = platform;
    g_nodes[platform].children.push_back(static_cast<int>(g_nodes.size()));
    g_nodes.push_back(std::move(n));
  };

  Node hid;
  hid.name = hid.cls = "IOHIDResource";
  hid.chain = {"IOHIDResource", "IOService", "IORegistryEntry", "OSObject"};
  publish(std::move(hid));

  if (identity::mac()) {
    Node disk;
    disk.name = disk.cls = "IOBlockStorageDriver";
    disk.chain = {"IOBlockStorageDriver", "IOService", "IORegistryEntry", "OSObject"};
    publish(std::move(disk));
  }

  auto str = [](const char* s) {
    Value v;
    v.t = Value::kString;
    v.s = s;
    return v;
  };
  auto service = [&](const char* cls, const char* base = nullptr) -> Node& {
    Node n;
    n.name = n.cls = cls;
    n.chain = {cls, "IOService", "IORegistryEntry", "OSObject"};
    if (base) n.chain.insert(n.chain.begin() + 1, base);
    n.props.dict.emplace_back("IOClass", str(cls));
    publish(std::move(n));
    return g_nodes.back();
  };
  if (!identity::mac()) service("AppleDiagnosticDataAccessReadOnly");
  if (bluetooth::socket_path) {
    Value chip, ids;
    chip.t = Value::kNumber;
    chip.num = 0x4387;
    ids.t = Value::kDict;
    ids.dict = {{"C", chip}, {"s", str("C2")}, {"P", str("Koa")}, {"V", str("USI")}};
    service("AppleOLYHAL").props.dict.emplace_back("HWIdentifiers", std::move(ids));
    service("AppleBluetoothModule");
    service("AppleConvergedIPCOLYBTControl", "AppleConvergedIPCControl");
  }

  if (!gpu::present()) return;
  auto flag = [](bool b) {
    Value v;
    v.t = Value::kBool;
    v.b = b;
    return v;
  };
  auto le4 = [](uint32_t x) {
    Value v;
    v.t = Value::kData;
    const uint8_t b[4] = {static_cast<uint8_t>(x & 0xff), static_cast<uint8_t>((x >> 8) & 0xff),
                          static_cast<uint8_t>((x >> 16) & 0xff), static_cast<uint8_t>((x >> 24) & 0xff)};
    v.s.assign(reinterpret_cast<const char*>(b), 4);
    return v;
  };
  uint32_t vendor_id = 0, device_id = 0;
  int gpu_parent = platform;
  if (gpu::pci_ids(&vendor_id, &device_id)) {
    Node dev;
    dev.name = "gpu";
    dev.cls = "AppleARMIODevice";
    dev.chain = {"AppleARMIODevice", "IOPlatformDevice", "IOService", "IORegistryEntry", "OSObject"};
    dev.props.dict = {{"IOClass", str("AppleARMIODevice")},
                      {"vendor-id", le4(vendor_id)},
                      {"device-id", le4(device_id)},
                      {"class-code", le4(0x030000)}};
    publish(std::move(dev));
    gpu_parent = static_cast<int>(g_nodes.size() - 1);
  }
  Node n;
  n.name = n.cls = "RgfxAccelerator";
  n.chain = {"RgfxAccelerator", "IOGPU", gpu::kServiceClass, "IOGraphicsAccelerator2",
             "IOAccelerator", "IOService", "IORegistryEntry", "OSObject"};
  n.props.dict = {{"IOClass", str("RgfxAccelerator")},
                  {"IOProviderClass", str("IOResources")},
                  {"IOMatchCategory", str(gpu::kServiceClass)},
                  {"MetalPluginName", str("reims-graphics")},
                  {"MetalPluginClassName", str("RgfxMetalDevice")},
                  {"IOGLESBundleName", str("AppleMetalGLRenderer")},
                  {"IOGLESMetalBundleName", str("AppleMetalGLRenderer")},
                  {"IOGLESDefaultUseMetal", flag(true)},
                  {"model", str("GPU")}};
  n.id = ++top;
  n.planes = 1;
  n.props.t = Value::kDict;
  n.parent = gpu_parent;
  g_nodes[gpu_parent].children.push_back(static_cast<int>(g_nodes.size()));
  g_nodes.push_back(std::move(n));
}

bool conforms(const Node& n, const std::string& cls);
void add_network_stack() {
  int resources = -1;
  int platform = -1;
  bool have_stack = false;
  bool have_iface = false;
  uint64_t top = 0;
  for (size_t i = 0; i < g_nodes.size(); ++i) {
    if (g_nodes[i].cls == "IONetworkStack") have_stack = true;
    if (g_nodes[i].cls == "IONetworkInterface") have_iface = true;
    if (resources < 0 && g_nodes[i].cls == "IOResources") resources = static_cast<int>(i);
    if (platform < 0 && g_nodes[i].cls == "AppleARMPE") platform = static_cast<int>(i);
    if (g_nodes[i].id > top) top = g_nodes[i].id;
  }
  auto str = [](const char* s) {
    Value v;
    v.t = Value::kString;
    v.s = s;
    return v;
  };
  auto num = [](uint64_t x, uint32_t bits = 64) {
    Value v;
    v.t = Value::kNumber;
    v.num = x;
    v.bits = bits;
    return v;
  };
  auto flag = [](bool b) {
    Value v;
    v.t = Value::kBool;
    v.b = b;
    return v;
  };
  auto bytes = [](const uint8_t* p, size_t n) {
    Value v;
    v.t = Value::kData;
    v.s.assign(reinterpret_cast<const char*>(p), n);
    return v;
  };
  if (!have_stack && resources >= 0) {
    Node n;
    n.name = n.cls = "IONetworkStack";
    n.chain = {"IONetworkStack", "IOService", "IORegistryEntry", "OSObject"};
    n.id = ++top;
    n.planes = 1;
    n.props.t = Value::kDict;
    n.props.dict = {{"IOClass", str("IONetworkStack")},
                    {"IOProviderClass", str("IOResources")},
                    {"IOMatchCategory", str("IONetworkStack")},
                    {"IOUserClientClass", str("IONetworkStackUserClient")}};
    n.parent = resources;
    g_nodes[resources].children.push_back(static_cast<int>(g_nodes.size()));
    g_nodes.push_back(std::move(n));
  }
  if (!have_iface && platform >= 0) {
    if (wifi::enabled()) {
      bool have_dt_wlan = false;
      for (size_t i = 0; i < g_nodes.size(); ++i) {
        if ((g_nodes[i].planes & 2) && g_nodes[i].name == "wlan") have_dt_wlan = true;
      }
      if (!have_dt_wlan && g_dt_root >= 0) {
        Node dt;
        dt.name = "wlan";
        dt.cls = "IOPlatformDevice";
        dt.chain = {"IOPlatformDevice", "IOService", "IORegistryEntry", "OSObject"};
        dt.id = ++top;
        dt.planes = 2;
        dt.props.t = Value::kDict;
        dt.props.dict = {{"name", bytes(reinterpret_cast<const uint8_t*>("wlan"), 5)},
                         {"compatible", bytes(reinterpret_cast<const uint8_t*>("wlan"), 5)},
                         {"device_type", bytes(reinterpret_cast<const uint8_t*>("network"), 8)},
                         {"mac-address-wifi0", bytes(device_id::mac_wifi(), 6)}};
        dt.parent = g_dt_root;
        g_nodes[g_dt_root].children.push_back(static_cast<int>(g_nodes.size()));
        g_nodes.push_back(std::move(dt));
      }

      int bus_idx = static_cast<int>(g_nodes.size());
      Node bus;
      bus.name = "wlan";
      bus.cls = "AppleARMIODevice";
      bus.chain = {"AppleARMIODevice", "IOService", "IORegistryEntry", "OSObject"};
      bus.id = ++top;
      bus.planes = 1;
      bus.props.t = Value::kDict;
      bus.props.dict = {{"name", str("wlan")},
                        {"IOClass", str("AppleARMIODevice")}};
      bus.parent = platform;
      g_nodes[platform].children.push_back(bus_idx);
      g_nodes.push_back(std::move(bus));

      int ctl_idx = static_cast<int>(g_nodes.size());
      Node ctl;
      ctl.name = "iDroidWLANController";
      ctl.cls = "IO80211Controller";
      ctl.chain = {"IO80211Controller", "IOEthernetController", "IONetworkController",
                   "IOService", "IORegistryEntry", "OSObject"};
      ctl.id = ++top;
      ctl.planes = 1;
      ctl.props.t = Value::kDict;
      ctl.props.dict = {{"IOClass", str("IO80211Controller")},
                        {"IOProviderClass", str("AppleARMIODevice")},
                        {"IOMACAddress", bytes(device_id::mac_wifi(), 6)},
                        {"IOBuiltin", flag(true)}};
      ctl.parent = bus_idx;
      g_nodes[bus_idx].children.push_back(ctl_idx);
      g_nodes.push_back(std::move(ctl));

      int if_idx = static_cast<int>(g_nodes.size());
      Node iface;
      iface.name = "en0";
      iface.cls = "IO80211Interface";
      iface.chain = {"IO80211Interface", "IOEthernetInterface", "IONetworkInterface",
                     "IOService", "IORegistryEntry", "OSObject"};
      iface.id = ++top;
      iface.planes = 1;
      iface.props.t = Value::kDict;
      iface.props.dict = {{"IOClass", str("IO80211Interface")},
                          {"IOProviderClass", str("IO80211Controller")},
                          {"IOInterfaceName", str("en0")},
                          {"BSD Name", str("en0")},
                          {"IOInterfaceNamePrefix", str("en")},
                          {"IOInterfaceUnit", num(0, 32)},
                          {"IOInterfaceType", num(6, 32)},
                          {"IOBuiltin", flag(true)},
                          {"IOPrimaryInterface", flag(true)},
                          {"IO80211InterfaceRole", str("Infrastructure")},
                          {"IOMACAddress", bytes(device_id::mac_wifi(), 6)}};
      iface.parent = ctl_idx;
      g_nodes[ctl_idx].children.push_back(if_idx);
      g_nodes.push_back(std::move(iface));
      return;
    }
    const uint8_t* en0_mac = device_id::mac_wifi();
    int bus_idx = static_cast<int>(g_nodes.size());
    Node bus;
    bus.name = "idroid-net";
    bus.cls = "IOService";
    bus.chain = {"IOService", "IORegistryEntry", "OSObject"};
    bus.id = ++top;
    bus.planes = 1;
    bus.props.t = Value::kDict;
    bus.props.dict = {{"name", str("ethernet")}};
    bus.parent = platform;
    g_nodes[platform].children.push_back(bus_idx);
    g_nodes.push_back(std::move(bus));

    int ctl_idx = static_cast<int>(g_nodes.size());
    Node ctl;
    ctl.name = ctl.cls = "IOEthernetController";
    ctl.chain = {"IOEthernetController", "IONetworkController", "IOService", "IORegistryEntry", "OSObject"};
    ctl.id = ++top;
    ctl.planes = 1;
    ctl.props.t = Value::kDict;
    ctl.props.dict = {{"IOClass", str("IOEthernetController")},
                      {"IOProviderClass", str("IOService")},
                      {"IOMACAddress", bytes(en0_mac, 6)},
                      {"IOBuiltin", flag(true)}};
    ctl.parent = bus_idx;
    g_nodes[bus_idx].children.push_back(ctl_idx);
    g_nodes.push_back(std::move(ctl));

    int if_idx = static_cast<int>(g_nodes.size());
    Node iface;
    iface.name = "en0";
    iface.cls = "IOEthernetInterface";
    iface.chain = {"IOEthernetInterface", "IONetworkInterface", "IOService", "IORegistryEntry", "OSObject"};
    iface.id = ++top;
    iface.planes = 1;
    iface.props.t = Value::kDict;
    iface.props.dict = {{"IOClass", str("IOEthernetInterface")},
                        {"IOProviderClass", str("IOEthernetController")},
                        {"BSD Name", str("en0")},
                        {"IOInterfaceNamePrefix", str("en")},
                        {"IOInterfaceUnit", num(0)},
                        {"IOInterfaceType", num(6)},
                        {"IOBuiltin", flag(true)},
                        {"IOPrimaryInterface", flag(true)},
                        {"IOMACAddress", bytes(en0_mac, 6)}};
    iface.parent = ctl_idx;
    g_nodes[ctl_idx].children.push_back(if_idx);
    g_nodes.push_back(std::move(iface));
  }
}

void add_smc() {
  int parent = -1;
  uint64_t top = 0;
  for (size_t i = 0; i < g_nodes.size(); ++i) {
    if (conforms(g_nodes[i], "AppleSMC")) return;
    if (parent < 0 && g_nodes[i].cls == "IOResources") parent = static_cast<int>(i);
    if (g_nodes[i].id > top) top = g_nodes[i].id;
  }
  if (parent < 0) return;
  auto str = [](const char* s) {
    Value v;
    v.t = Value::kString;
    v.s = s;
    return v;
  };
  Node n;
  n.name = n.cls = "AppleSMCKeysEndpoint";
  n.chain = {"AppleSMCKeysEndpoint", "AppleSMC", "IOService", "IORegistryEntry", "OSObject"};
  n.id = top + 1;
  n.planes = 1;
  n.props.t = Value::kDict;
  n.props.dict = {{"IOClass", str("AppleSMCKeysEndpoint")},
                  {"IOProviderClass", str("IOResources")},
                  {"IOUserClientClass", str("AppleSMCClient")}};
  n.parent = parent;
  g_nodes[parent].children.push_back(static_cast<int>(g_nodes.size()));
  g_nodes.push_back(std::move(n));
}

void add_haptics() {
  int parent = -1;
  uint64_t top = 0;
  for (size_t i = 0; i < g_nodes.size(); ++i) {
    if (g_nodes[i].cls == "AHSFirmwareReadyNotifier") return;
    if (parent < 0 && g_nodes[i].name == "haptics-support-interface") parent = static_cast<int>(i);
    if (g_nodes[i].id > top) top = g_nodes[i].id;
  }
  if (parent < 0) return;
  Value cls;
  cls.t = Value::kString;
  cls.s = "AHSFirmwareReadyNotifier";
  Node n;
  n.name = n.cls = cls.s;
  n.chain = {cls.s, "IOService", "IORegistryEntry", "OSObject"};
  n.id = top + 1;
  n.planes = 1;
  n.props.t = Value::kDict;
  n.props.dict = {{"IOClass", cls}};
  n.parent = parent;
  g_nodes[parent].children.push_back(static_cast<int>(g_nodes.size()));
  g_nodes.push_back(std::move(n));
}

Value make_num(uint64_t n, uint32_t bits = 64) {
  Value v;
  v.t = Value::kNumber;
  v.num = n;
  v.bits = bits;
  return v;
}

void set_prop(Value& dict, const char* key, Value val) {
  if (dict.t != Value::kDict) dict.t = Value::kDict;
  for (auto& kv : dict.dict) {
    if (kv.first == key) {
      kv.second = std::move(val);
      return;
    }
  }
  dict.dict.emplace_back(key, std::move(val));
}

void sync_display_timing() {
  if (!g_panel_width && !g_panel_height && hostlink::g_refresh_hz <= 0) return;
  auto find_mut = [](Value& dict, const char* key) -> Value* {
    if (dict.t != Value::kDict) return nullptr;
    for (auto& kv : dict.dict)
      if (kv.first == key) return &kv.second;
    return nullptr;
  };
  const uint32_t w = kPanelWidth;
  const uint32_t h = kPanelHeight;
  const uint32_t ppi = kPanelPpi ? kPanelPpi : 227;
  const uint32_t hz = hostlink::g_refresh_hz > 0 ? static_cast<uint32_t>(hostlink::g_refresh_hz) : 0;
  for (auto& n : g_nodes) {
    if (n.cls != "IOMobileFramebufferShim") continue;
    if (hz) {
      Value refresh;
      const uint64_t fixed = (uint64_t{1} << 32) / hz;
      const uint64_t ticks = commpage::kFrequency / hz;
      set_prop(refresh, "displayMinRefreshInterval", make_num(fixed));
      set_prop(refresh, "displayMaxRefreshInterval", make_num(fixed));
      set_prop(refresh, "displayMinRefreshIntervalMachTime", make_num(ticks));
      set_prop(refresh, "displayMaxRefreshIntervalMachTime", make_num(ticks));
      set_prop(refresh, "displayRefreshStep", make_num(0));
      set_prop(refresh, "displayRefreshStepMachTime", make_num(0));
      set_prop(n.props, "IOMFBDisplayRefresh", std::move(refresh));
    }
    Value* timings = find_mut(n.props, "TimingElements");
    if (!timings || timings->t != Value::kArray || timings->arr.empty()) continue;
    Value& elem = timings->arr[0];
    if (g_panel_width && g_panel_height) {
      if (Value* ha = find_mut(elem, "HorizontalAttributes")) {
        set_prop(*ha, "Active", make_num(w, 32));
        set_prop(*ha, "Total", make_num(w + 80, 32));
      }
      if (Value* va = find_mut(elem, "VerticalAttributes")) {
        set_prop(*va, "Active", make_num(h, 32));
        set_prop(*va, "Total", make_num(h + 60, 32));
      }
      set_prop(n.props, "IOFBTransform", make_num(w > h ? 0 : 3, 32));
      if (Value* da = find_mut(n.props, "DisplayAttributes")) {
        if (find_mut(*da, "NativeFormatHorizontalPixels"))
          set_prop(*da, "NativeFormatHorizontalPixels", make_num(w, 32));
        if (find_mut(*da, "NativeFormatVerticalPixels"))
          set_prop(*da, "NativeFormatVerticalPixels", make_num(h, 32));
        if (Value* pa = find_mut(*da, "ProductAttributes")) {
          uint32_t w_cm = std::max(1u, static_cast<uint32_t>((uint64_t)w * 254 / (ppi * 100)));
          uint32_t h_cm = std::max(1u, static_cast<uint32_t>((uint64_t)h * 254 / (ppi * 100)));
          set_prop(*pa, "MaxHorizontalImageSize", make_num(w_cm, 32));
          set_prop(*pa, "MaxVerticalImageSize", make_num(h_cm, 32));
        }
      }
    }
    if (hz) {
      uint64_t rate16 = static_cast<uint64_t>(hz) << 16;
      if (Value* ha = find_mut(elem, "HorizontalAttributes")) {
        set_prop(*ha, "SyncRate", make_num(rate16, 32));
        set_prop(*ha, "PreciseSyncRate", make_num(rate16, 32));
      }
      if (Value* va = find_mut(elem, "VerticalAttributes")) {
        set_prop(*va, "SyncRate", make_num(rate16, 32));
        set_prop(*va, "PreciseSyncRate", make_num(rate16, 32));
      }
    }
    if (Value* pref = find_mut(n.props, "PreferredTimingElements");
        pref && pref->t == Value::kArray && !pref->arr.empty()) {
      pref->arr[0] = elem;
    }
    if (identity::mac()) {
      Value layers;
      layers.t = Value::kDict;
      set_prop(layers, "MaxNumLayers", make_num(2, 32));
      Value ffr;
      ffr.t = Value::kBool;
      ffr.b = false;
      set_prop(layers, "FullFrameRequired", std::move(ffr));
      set_prop(n.props, "IOMFBNumLayers", std::move(layers));
      Value tval;
      tval.t = Value::kBool;
      tval.b = true;
      set_prop(n.props, "IOMFBRGBMultiPlaneSupportKey", tval);
      set_prop(n.props, "IOMFBRGBSupportsCursorOnSCLregionKey", tval);
      Value src;
      src.t = Value::kDict;
      set_prop(src, "MaxSrcBufferWidth", make_num(16384, 32));
      set_prop(src, "MaxSrcBufferHeight", make_num(16384, 32));
      set_prop(src, "MaxSrcRectWidth", make_num(5120, 32));
      set_prop(src, "MaxSrcRectTotal", make_num(5120ull * 4096, 32));
      set_prop(src, "IOMFBMaxCompressedSizeInBytes", make_num(0, 32));
      set_prop(n.props, "IOMFBMaxSrcPixels", std::move(src));
    }
  }
}

bool formatted_container() {
  std::string disk = std::string(path::root()) + "/../disks/disk0s1";
  int fd = open(disk.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0) return false;
  char magic[4];
  bool formatted = pread(fd, magic, sizeof magic, 32) == sizeof magic && !memcmp(magic, "NXSB", 4);
  close(fd);
  return formatted;
}

std::string backlight_file() { return std::string(path::root()) + "/../backlight"; }

void keep_backlight(const Value& display) {
  const Value* nits = display.get("NitsPhysical");
  const Value* brightness = display.get("Brightness");
  if (!nits || !brightness || nits->t != Value::kNumber || brightness->t != Value::kNumber) return;
  static backlight::Keeper keeper;
  backlight::Level now;
  if (!backlight::level_of(nits->real(), brightness->real(), &now)) return;
  if (!keeper.keep(backlight_file().c_str(), now)) ILOG(kMissing, "backlight: level not kept: errno %d", errno);
}

void restore_backlight() {
  backlight::Level level;
  if (!backlight::kept(backlight_file().c_str(), &level)) return;
  const auto entry = [](Value* v, const char* key) -> Value* {
    if (v && v->t == Value::kDict)
      for (auto& kv : v->dict)
        if (kv.first == key) return &kv.second;
    return nullptr;
  };
  const auto put = [&](Value* param, uint64_t v) {
    const Value* least = entry(param, "min");
    const Value* most = entry(param, "max");
    if (least && most && v >= least->num && v <= most->num) set_prop(*param, "value", make_num(v));
  };
  for (auto& n : g_nodes) {
    if (n.cls != "AppleARMBacklight") continue;
    Value* params = entry(&n.props, "IODisplayParameters");
    put(entry(params, "BrightnessMilliNits"), level.milli_nits);
    put(entry(params, "brightness"), level.brightness);
  }
}

void share_backlight_table() {
  constexpr const char* kTable = "backlight-marketing-table";
  for (auto& n : g_nodes) {
    if (n.cls != "AppleARMBacklight" || n.parent < 0 || n.props.get(kTable)) continue;
    if (const Value* table = g_nodes[n.parent].props.get(kTable)) set_prop(n.props, kTable, *table);
  }
}

void size_disk() {
  char hp[path::kMax];
  path::resolve("/private/var", true, hp);
  struct statfs hs{};
  statfs(hp, &hs);
  const uint64_t size = static_cast<uint64_t>(hs.f_blocks) * hs.f_bsize;
  constexpr uint64_t kIscSize = 512ull << 20;
  int whole_disk = -1;
  uint64_t top = 0, partitions_end = 0;
  for (size_t i = 0; i < g_nodes.size(); ++i) {
    auto& n = g_nodes[i];
    if (n.id > top) top = n.id;
    if (n.cls != "IOMedia" && n.cls != "AppleAPFSMedia" && n.cls != "AppleAPFSVolume") continue;
    if (n.cls == "IOMedia" && conforms(n, "AppleAPFSMedia") && identity::homeview() && !formatted_container())
      std::erase(n.chain, "AppleAPFSMedia");
    const Value* base = n.props.get("Base");
    if (base) partitions_end = std::max(partitions_end, base->num + size);
    for (auto& kv : n.props.dict)
      if (kv.first == "Size" && kv.second.num != kIscSize) kv.second.num = size;
    if (whole_disk < 0 && n.cls == "IOMedia") {
      const Value* bsd = n.props.get("BSD Name");
      const Value* whole = n.props.get("Whole");
      if (bsd && bsd->s == "disk0" && whole && whole->t == Value::kBool && whole->b)
        whole_disk = static_cast<int>(i);
    }
  }
  if (whole_disk >= 0 && partitions_end)
    for (auto& kv : g_nodes[whole_disk].props.dict)
      if (kv.first == "Size") kv.second.num = partitions_end;
  if (whole_disk >= 0) {
    bool has_blk = false;
    for (int p = g_nodes[whole_disk].parent; p >= 0; p = g_nodes[p].parent) {
      if (conforms(g_nodes[p], "IOBlockStorageDevice")) { has_blk = true; break; }
    }
    if (!has_blk && g_nodes[whole_disk].parent >= 0) {
      int par = g_nodes[whole_disk].parent;
      int blk_idx = static_cast<int>(g_nodes.size());
      Node blk;
      blk.name = blk.cls = "IOBlockStorageDevice";
      blk.chain = {"IOBlockStorageDevice", "IOService", "IORegistryEntry", "OSObject"};
      blk.id = ++top;
      blk.planes = 1;
      blk.props.t = Value::kDict;
      blk.parent = par;
      blk.children.push_back(whole_disk);
      g_nodes.push_back(std::move(blk));
      g_nodes[whole_disk].parent = blk_idx;
      for (int& c : g_nodes[par].children)
        if (c == whole_disk) { c = blk_idx; break; }
    }
  }
  if (identity::mac()) {
    for (auto& cont : g_nodes) {
      if (cont.cls != "AppleAPFSContainer") continue;
      int sys_idx = -1, data_idx = -1;
      for (int c : cont.children) {
        if (c < 0 || static_cast<size_t>(c) >= g_nodes.size()) continue;
        const Node& v = g_nodes[c];
        if (v.cls != "AppleAPFSVolume") continue;
        const Value* role = v.props.get("RoleValue");
        if (!role || role->t != Value::kNumber) continue;
        if (role->num == 0x1 && sys_idx < 0) sys_idx = c;
        else if (role->num == 0x40 && data_idx < 0) data_idx = c;
      }
      if (sys_idx < 0 || data_idx < 0) continue;
      const Value* sys_uuid = g_nodes[sys_idx].props.get("UUID");
      if (!sys_uuid || sys_uuid->t != Value::kString || sys_uuid->s.empty()) continue;
      Value vg;
      vg.t = Value::kString;
      vg.s = sys_uuid->s;
      if (!g_nodes[sys_idx].props.get("VolGroupUUID"))
        set_prop(g_nodes[sys_idx].props, "VolGroupUUID", vg);
      if (!g_nodes[data_idx].props.get("VolGroupUUID"))
        set_prop(g_nodes[data_idx].props, "VolGroupUUID", vg);
      std::erase_if(g_nodes[sys_idx].children, [&](int s) {
        if (s < 0 || static_cast<size_t>(s) >= g_nodes.size() ||
            g_nodes[s].cls != "AppleAPFSSnapshot")
          return false;
        g_nodes[s].parent = -1;
        g_nodes[s].planes = 0;
        g_nodes[s].id = 0;
        g_nodes[s].name.clear();
        g_nodes[s].cls.clear();
        g_nodes[s].chain.clear();
        g_nodes[s].props.dict.clear();
        return true;
      });
    }
  }
}

template <typename Slot, size_t N>
void add_devices(uint32_t usage, Slot (&slots)[N], int Node::*member) {
  int first = hid_node_of(kUsagePageGenericDesktop, usage);
  if (first < 0) return;
  if (const Value* builtin = g_nodes[first].props.get("Built-In"); builtin && builtin->b) return;
  uint64_t last = 0;
  for (const auto& node : g_nodes) if (node.id > last) last = node.id;
  for (unsigned i = 0; i < N; ++i) {
    int index = first;
    if (i) {
      Node extra = g_nodes[first];
      extra.name += std::to_string(i);
      extra.id = ++last;
      index = static_cast<int>(g_nodes.size());
      g_nodes[extra.parent].children.push_back(index);
      g_nodes.push_back(std::move(extra));
    }
    g_nodes[index].*member = i;
    slots[i].node = index;
  }
}

void configure_platform() {
  int platform = -1;
  for (size_t i = 0; i < g_nodes.size(); ++i) {
    if (g_nodes[i].cls == "AppleARMPE" || conforms(g_nodes[i], "IOPlatformExpert")) {
      platform = static_cast<int>(i);
      break;
    }
  }
  if (platform < 0 && g_dt_root < 0) return;

  if (g_default_serial.empty()) {
    if (g_dt_root >= 0) {
      if (const Value* v = g_nodes[g_dt_root].props.get("serial-number"); v && !v->s.empty()) {
        std::string s = v->s;
        while (!s.empty() && s.back() == 0) s.pop_back();
        if (!s.empty()) g_default_serial = std::move(s);
      }
    }
    if (g_default_serial.empty() && platform >= 0) {
      if (const Value* v = g_nodes[platform].props.get("IOPlatformSerialNumber"); v && !v->s.empty())
        g_default_serial = v->s;
    }
    if (g_default_serial.empty()) g_default_serial = "F2LXJ0NN0D27";
  }

  const bool is_mac = identity::mac();
  const bool is_pad = strncmp(identity::get().machine, "iPad", 4) == 0;
  const bool apply_identity = device_id::active() || device_id::read_failed();
  const std::string serial = g_serial_override[0]
                                 ? std::string(g_serial_override)
                                 : (apply_identity ? std::string(device_id::serial(is_mac, is_pad))
                                                   : g_default_serial);
  Value serial_str;
  serial_str.t = Value::kString;
  serial_str.s = serial;
  Value serial_data;
  serial_data.t = Value::kData;
  serial_data.s = serial;
  serial_data.s.push_back('\0');

  Value uuid_str;
  Value mlb_data;
  Value ecid_data;
  Value mac_wifi_data;
  Value mac_bt_data;
  Value mac_eth_data;
  if (apply_identity) {
    uuid_str.t = Value::kString;
    uuid_str.s = device_id::uuid_str(is_mac);

    mlb_data.t = Value::kData;
    mlb_data.s = device_id::mlb();
    mlb_data.s.push_back('\0');

    uint64_t ecid_le = device_id::ecid();
    uint8_t ecid_bytes[8];
    for (int i = 0; i < 8; ++i) ecid_bytes[i] = static_cast<uint8_t>((ecid_le >> (i * 8)) & 0xFFu);
    ecid_data.t = Value::kData;
    ecid_data.s.assign(reinterpret_cast<const char*>(ecid_bytes), sizeof ecid_bytes);

    mac_wifi_data.t = Value::kData;
    mac_wifi_data.s.assign(reinterpret_cast<const char*>(device_id::mac_wifi()), 6);
    mac_bt_data.t = Value::kData;
    mac_bt_data.s.assign(reinterpret_cast<const char*>(device_id::mac_bt()), 6);
    mac_eth_data.t = Value::kData;
    mac_eth_data.s.assign(reinterpret_cast<const char*>(device_id::mac_eth()), 6);
  }

  if (platform >= 0) {
    if (g_nodes[platform].cls == "AppleARMPE") {
      g_nodes[platform].chain = {"AppleARMPE", "IODTPlatformExpert", "IOPlatformExpert",
                                 "IOService", "IORegistryEntry", "OSObject"};
      if (g_dt_root < 0)
        g_nodes[platform].chain.insert(g_nodes[platform].chain.begin() + 3, "IOPlatformExpertDevice");
    } else if (g_dt_root < 0 && !conforms(g_nodes[platform], "IOPlatformExpertDevice")) {
      g_nodes[platform].chain.push_back("IOPlatformExpertDevice");
    }
    set_prop(g_nodes[platform].props, "IOPlatformSerialNumber", serial_str);
    set_prop(g_nodes[platform].props, "serial-number", serial_data);
    if (apply_identity) set_prop(g_nodes[platform].props, "IOPlatformUUID", uuid_str);
  }

  if (g_dt_root >= 0) {
    Node& dt = g_nodes[g_dt_root];
    dt.cls = "IOPlatformExpertDevice";
    dt.chain = {"IOPlatformExpertDevice", "IOService", "IORegistryEntry", "OSObject"};
    dt.planes |= 1;
    set_prop(dt.props, "IOPlatformSerialNumber", serial_str);
    set_prop(dt.props, "serial-number", serial_data);
    if (apply_identity) {
      set_prop(dt.props, "IOPlatformUUID", uuid_str);
      set_prop(dt.props, "mlb-serial-number", mlb_data);
    }
    if (platform >= 0) {
      for (const char* k : {"IOPlatformUUID", "model", "compatible"}) {
        if (!dt.props.get(k)) {
          if (const Value* v = g_nodes[platform].props.get(k)) set_prop(dt.props, k, *v);
        }
      }
    }
  }

  if (apply_identity) {
    for (Node& n : g_nodes) {
      if (!(n.planes & 2)) continue;
      if (n.props.get("serial-number")) set_prop(n.props, "serial-number", serial_data);
      if (n.props.get("mlb-serial-number")) set_prop(n.props, "mlb-serial-number", mlb_data);
      if (n.props.get("unique-chip-id") || n.name == "chosen") set_prop(n.props, "unique-chip-id", ecid_data);
      if (n.props.get("mac-address-wifi0")) set_prop(n.props, "mac-address-wifi0", mac_wifi_data);
      if (n.props.get("mac-address-bluetooth0")) set_prop(n.props, "mac-address-bluetooth0", mac_bt_data);
      if (n.props.get("mac-address-ethernet0")) set_prop(n.props, "mac-address-ethernet0", mac_eth_data);
      if (n.props.get("local-mac-address")) {
        const Value* mac = &mac_wifi_data;
        if (n.name.find("bluetooth") != std::string::npos || n.name == "bt") mac = &mac_bt_data;
        else if (n.name.find("ethernet") != std::string::npos) mac = &mac_eth_data;
        set_prop(n.props, "local-mac-address", *mac);
      }
    }
  }

  if (identity::model_overridden()) {
    const auto& id = identity::get();
    Value model_data;
    model_data.t = Value::kData;
    model_data.s = std::string(id.machine);
    model_data.s.push_back('\0');
    Value compat_data;
    compat_data.t = Value::kData;
    compat_data.s = std::string(id.board);
    compat_data.s.push_back('\0');
    compat_data.s += id.machine;
    compat_data.s.push_back('\0');
    compat_data.s += "AppleARM";
    compat_data.s.push_back('\0');
    if (platform >= 0) {
      set_prop(g_nodes[platform].props, "model", model_data);
      set_prop(g_nodes[platform].props, "compatible", compat_data);
    }
    if (g_dt_root >= 0) {
      set_prop(g_nodes[g_dt_root].props, "model", model_data);
      set_prop(g_nodes[g_dt_root].props, "compatible", compat_data);
    }
    for (auto& n : g_nodes) {
      if (n.name != "product") continue;
      set_prop(n.props, "sub-product-type", model_data);
      set_prop(n.props, "fdr-product-type", model_data);
    }
  }
}

void load() {
  if (g_loaded.load(std::memory_order_acquire)) return;
  Hold hold(g_load_lock);
  if (g_loaded.load(std::memory_order_relaxed)) return;
  struct Done { ~Done() { g_loaded.store(true, std::memory_order_release); } } done;
  char hp[path::kMax];
  path::resolve("/System/Library/Caches/idroid/registry.bin", true, hp);
  int fd = open(hp, O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    logf("ikernel: no IOKit registry at %s", hp);
    g_nodes.emplace_back();
    g_nodes[0].name = "Root";
    g_nodes[0].cls = "IORegistryEntry";
    g_nodes[0].planes = 3;
    return;
  }
  std::vector<uint8_t> buf;
  uint8_t tmp[65536];
  ssize_t r;
  while ((r = read(fd, tmp, sizeof tmp)) > 0) buf.insert(buf.end(), tmp, tmp + r);
  close(fd);
  Value root;
  if (!BinParser(buf.data(), buf.size()).parse(&root)) fatal("IOKit registry: bad file");
  add_node(root, -1);
  if (identity::display_scale() != 3) {
    for (auto& n : g_nodes) {
      if (n.name != "chosen") continue;
      for (auto& [key, v] : n.props.dict)
        if (key == "display-scale" && v.t == Value::kData && v.s.size() == 4)
          v.s[0] = static_cast<char>(identity::display_scale());
    }
  }
  Node* product = nullptr;
  for (auto& n : g_nodes)
    if (n.name == "product") product = &n;
  g_native_island = false;
  if (product)
    if (const Value* v = product->props.get("island-notch-location"))
      g_native_island = v->s.find_first_not_of('\0') != std::string::npos;
  if (product && identity::phone() && (g_dynamic_island || g_native_island)) {
    const unsigned scale = identity::display_scale();
    const int w = static_cast<int>(kPanelWidth / scale), h = static_cast<int>(kPanelHeight / scale);
    auto distance = [w, h](const gen::IslandPhone& m) {
      const int dw = static_cast<int>(m.width) - w, dh = static_cast<int>(m.height) - h;
      return dw * dw + dh * dh;
    };
    const gen::IslandPhone* model = &gen::kIslandPhones[0];
    for (const auto& m : gen::kIslandPhones)
      if (distance(m) < distance(*model)) model = &m;
    auto u32 = [](uint32_t v) {
      Value d;
      d.t = Value::kData;
      d.s.assign(reinterpret_cast<const char*>(&v), 4);
      return d;
    };
    if (!g_native_island) set_prop(product->props, "island-notch-location", u32(1));
    set_prop(product->props, "artwork-device-subtype", u32(model->subtype));
    Value corner = u32(model->corner * scale);
    corner.s += u32(scale).s;
    set_prop(product->props, "display-corner-radius", std::move(corner));
  }
  sync_display_timing();
  configure_platform();
  size_disk();
  restore_backlight();
  if (identity::older()) share_backlight_table();
  add_virtual_services();
  add_credential_manager();
  for (size_t i = 0; i < g_nodes.size() && g_battery < 0; ++i)
    if (conforms(g_nodes[i], "IOPMPowerSource")) g_battery = static_cast<int>(i);
  add_devices(kUsageKeyboard, g_keyboards, &Node::keyboard);
  add_devices(2, g_mice, &Node::mouse);
  add_devices(kUsageGamepad, g_gamepads, &Node::gamepad);
  add_network_stack();
  add_smc();
  add_haptics();
  if (int touch = identity::phone() ? hid_node_of(0x0d, 4) : -1; touch >= 0 && g_nodes[touch].parent >= 0) {
    Node car = g_nodes[touch];
    car.name = "CarPlayTouchScreen";
    car.car_touch = true;
    car.children.clear();
    for (const auto& node : g_nodes) car.id = std::max(car.id, node.id);
    ++car.id;
    g_car_touch.node = static_cast<int>(g_nodes.size());
    g_nodes[car.parent].children.push_back(g_car_touch.node);
    g_nodes.push_back(std::move(car));
  }
  if (int consumer = identity::phone() ? hid_node_of(0x0c, 1) : -1;
      consumer >= 0 && g_nodes[consumer].parent >= 0) {
    Node ctrl = g_nodes[consumer];
    ctrl.name = "CarPlayControls";
    ctrl.car_controls = true;
    ctrl.children.clear();
    for (const auto& node : g_nodes) ctrl.id = std::max(ctrl.id, node.id);
    ++ctrl.id;
    g_car_controls.node = static_cast<int>(g_nodes.size());
    g_nodes[ctrl.parent].children.push_back(g_car_controls.node);
    g_nodes.push_back(std::move(ctrl));
  }
  if (int mouse = g_mice[0].node; mouse >= 0 && g_nodes[mouse].parent >= 0) {
    Node ptr = g_nodes[mouse];
    ptr.name = "UserPointer";
    ptr.mouse = -1;
    ptr.user_pointer = true;
    ptr.children.clear();
    for (const auto& node : g_nodes) ptr.id = std::max(ptr.id, node.id);
    ++ptr.id;
    g_user_pointer.node = static_cast<int>(g_nodes.size());
    g_nodes[ptr.parent].children.push_back(g_user_pointer.node);
    g_nodes.push_back(std::move(ptr));
  }
  add_package_services();
  ILOG(kLoad, "IOKit registry: %zu nodes", g_nodes.size());
}

Value& battery_prop(Value& dict, const char* key) {
  for (auto& kv : dict.dict)
    if (kv.first == key) return kv.second;
  fatal("IOKit registry: the battery has no %s", key);
}

void read_battery(Value& props) {
  battery::Report r;
  int64_t full;
  if (!battery::current(&r, &full)) return;
  Value& data = battery_prop(props, "BatteryData");
  auto flag = [&](const char* key, bool b) { battery_prop(props, key).b = b; };
  auto set = [](Value& dict, const char* key, int64_t n) {
    battery_prop(dict, key).num = static_cast<uint64_t>(n);
  };
  auto number = [&](const char* key, int64_t n) { set(props, key, n); };
  const bool external = r.plugged != 0;
  flag("BatteryInstalled", r.present != 0);
  flag("ExternalConnected", external);
  flag("AppleRawExternalConnected", external);
  flag("ExternalChargeCapable", external);
  flag("IsCharging", r.status == battery::kStatusCharging);
  flag("FullyCharged", r.status == battery::kStatusFull);
  flag("AtCriticalLevel", r.percent <= 1);
  number("CurrentCapacity", r.percent);
  if (full) {
    number("AppleRawMaxCapacity", full);
    number("NominalChargeCapacity", full);
    number("DesignCapacity", full);
  } else {
    full = static_cast<int64_t>(battery_prop(props, "DesignCapacity").num);
  }
  const int64_t left = r.charge >= 0 ? r.charge : full * r.percent / 100;
  number("AppleRawCurrentCapacity", left);
  number("Voltage", r.voltage);
  number("Amperage", r.current);
  number("InstantAmperage", r.current);
  number("Temperature", static_cast<int64_t>(r.temperature) * 10);
  if (r.cycles >= 0) number("CycleCount", r.cycles);
  for (const char* key : {"DesignCapacity", "NominalChargeCapacity", "FullAvailableCapacity", "AppleRawMaxCapacity"})
    set(data, key, full);
  set(data, "AppleRawCurrentCapacity", left);
  set(data, "StateOfCharge", r.percent);
  set(data, "Voltage", r.voltage);
  if (r.cycles >= 0) set(data, "CycleCount", r.cycles);
}

uint32_t keyboard_modifiers(uint32_t flags) {
  constexpr uint32_t masks[] = {0x40001, 0x20002, 0x80020, 0x100008, 0x42000, 0x20004, 0x80040, 0x100010,
                                0x10000, 0x800000};
  uint32_t result = 0;
  for (unsigned i = 0; i < std::size(masks); ++i)
    if (flags & (1u << (8 + i))) result |= masks[i];
  return result;
}

const char* pad_category(const hostlink::DeviceInfo& info) {
  if (info.vendor == 0x054c) {
    switch (info.product) {
      case 0x05c4: case 0x09cc: case 0x0ba0: return "ps4";
      case 0x0ce6: case 0x0df2: return "ps5";
    }
  }
  if (info.vendor == 0x057e && (info.product == 0x2009 || (info.product == 0x200e && (info.flags & kPadPair))))
    return "switch";
  if (info.vendor == 0x045e && (strstr(info.name, "Xbox") || info.product == 0x02e3 ||
      info.product == 0x0b00 || info.product == 0x0b05 || info.product == 0x0b22 || info.product == 0x0b13))
    return "xbox";
  return "mfi";
}

void pad_properties(const hostlink::DeviceInfo& info, const PadSettings& settings, Value& props) {
  auto text = [&](const char* key, const char* value) {
    Value v;
    v.t = Value::kString;
    v.s = value;
    set_prop(props, key, std::move(v));
  };
  const char* category = pad_category(info);
  text("GameControllerCategory", category);
  text("Manufacturer", info.vendor == 0x054c ? "Sony" : info.vendor == 0x045e ? "Microsoft" :
                       info.vendor == 0x057e ? "Nintendo" : "Android");
  if (!strcmp(category, "switch")) {
    text("JoyConControllerType", "Pro Controller");
    text("JoyConInputMode", "STANDARD-FULL");
  }
  set_prop(props, "iDroidGamepadFlags", make_num(info.flags, 32));
  if (info.flags & kPadRGB) set_prop(props, "iDroidGamepadColor", make_num(std::max(0, settings.color), 32));
  auto element = [](unsigned page, unsigned usage) {
    Value e;
    set_prop(e, "UsagePage", make_num(page));
    set_prop(e, "Usage", make_num(usage));
    return e;
  };
  if (info.flags & kPadPaddles) {
    for (auto& [key, pointer] : props.dict) if (key == "GameControllerPointer")
      for (auto& [name, list] : pointer.dict) if (name == "Elements")
        for (unsigned u = 13; u <= 16; ++u) list.arr.push_back(element(9, u));
  }
  if (info.flags & (kPadAccel | kPadGyro)) {
    set_prop(props, "iDroidGamepadMotion", make_num(settings.motion, 32));
    auto sensor = [&](const char* key, unsigned first) {
      Value collection, axes;
      axes.t = Value::kArray;
      for (unsigned i = 0; i < 3; ++i) axes.arr.push_back(element(0x20, first + i));
      set_prop(collection, "Elements", std::move(axes));
      set_prop(props, key, std::move(collection));
    };
    if (info.flags & kPadAccel) sensor("Accel", 0x453);
    if (info.flags & kPadGyro) sensor("Gyro", 0x457);
  }
}

void input_properties(const Node& node, Value& props, const uint32_t* generation) {
  hostlink::DeviceInfo info;
  PadSettings settings;
  {
    shm::Hold hold(g_inputs->lock);
    if (generation && *generation != g_inputs->generation(node)) {
      info = {};
    } else {
      info = g_inputs->device(node);
      if (node.gamepad >= 0) settings = g_inputs->settings[node.gamepad];
    }
  }
  if (node.car_touch) {
    auto str = [](const char* s) { Value v; v.t = Value::kString; v.s = s; return v; };
    auto flag = [](bool b) { Value v; v.t = Value::kBool; v.b = b; return v; };
    set_prop(props, "Built-In", flag(false));
    set_prop(props, "Transport", str("AirPlay"));
    set_prop(props, "Manufacturer", str(""));
    set_prop(props, "Product", str(info.name));
    set_prop(props, "VendorID", make_num(info.vendor));
    set_prop(props, "ProductID", make_num(info.product));
    set_prop(props, "displayUUID", str(info.uuid));
    set_prop(props, "isCarPlayDevice", flag(true));
    if (info.flags & kCarHasApproval)
      set_prop(props, "isApprovedCarPlayDevice", flag(info.flags & kCarApproved));
    return;
  }
  if (node.car_controls) {
    auto str = [](const char* s) { Value v; v.t = Value::kString; v.s = s; return v; };
    auto flag = [](bool b) { Value v; v.t = Value::kBool; v.b = b; return v; };
    auto pair = [](uint32_t page, uint32_t usage) {
      Value d;
      d.t = Value::kDict;
      d.dict.emplace_back("DeviceUsagePage", make_num(page));
      d.dict.emplace_back("DeviceUsage", make_num(usage));
      return d;
    };
    set_prop(props, "Built-In", flag(false));
    set_prop(props, "Transport", str("AirPlay"));
    set_prop(props, "Manufacturer", str(""));
    set_prop(props, "Product", str(*info.name ? info.name : "CarPlay Controls"));
    set_prop(props, "VendorID", make_num(info.vendor));
    set_prop(props, "ProductID", make_num(info.product));
    if (*info.uuid) set_prop(props, "displayUUID", str(info.uuid));
    set_prop(props, "isCarPlayDevice", flag(true));
    if (info.flags & kCarHasApproval)
      set_prop(props, "isApprovedCarPlayDevice", flag(info.flags & kCarApproved));
    set_prop(props, "PrimaryUsagePage", make_num(0x0cu));
    set_prop(props, "PrimaryUsage", make_num(0x01u));
    Value pairs;
    pairs.t = Value::kArray;
    pairs.arr.push_back(pair(0x0cu, 0x01u));
    pairs.arr.push_back(pair(0x01u, 0x08u));
    pairs.arr.push_back(pair(0x01u, 0x80u));
    pairs.arr.push_back(pair(0x0bu, 0x01u));
    pairs.arr.push_back(pair(0x01u, 0x06u));
    set_prop(props, "DeviceUsagePairs", std::move(pairs));
    return;
  }
  if (node.user_pointer) {
    auto str = [](const char* s) { Value v; v.t = Value::kString; v.s = s; return v; };
    auto flag = [](bool b) { Value v; v.t = Value::kBool; v.b = b; return v; };
    set_prop(props, "Built-In", flag(false));
    set_prop(props, "Transport", str("USB"));
    set_prop(props, "Manufacturer", str(""));
    set_prop(props, "Product", str(*info.name ? info.name : "Virtual Pointer"));
    set_prop(props, "VendorID", make_num(info.vendor));
    set_prop(props, "ProductID", make_num(info.product));
    set_prop(props, "PrimaryUsagePage", make_num(0x01u));
    set_prop(props, "PrimaryUsage", make_num(0x02u));
    return;
  }
  for (auto& [key, v] : props.dict) {
    if (key == "KeyboardEnabled") v.b = info.flags & 1;
    else if (key == "VendorID") v.num = info.vendor;
    else if (key == "ProductID") v.num = info.product;
    else if (key == "LocationID") v.num = node.gamepad >= 0 ? 0x200 + node.gamepad :
                                          node.mouse >= 0 ? 0x100 + node.mouse : node.keyboard + 1;
    else if (key == "Product" && *info.name) v.s = info.name;
    else if (key == "Manufacturer" && node.gamepad < 0) v.s = "";
    else if (key == "Transport") v.s = info.flags & 4 ? "Bluetooth" : info.flags & 8 ? "USB" : "Virtual";
  }
  if (*info.uuid) {
    Value serial;
    serial.t = Value::kString;
    serial.s = info.uuid;
    props.dict.emplace_back("PhysicalDeviceUniqueID", serial);
    props.dict.emplace_back("SerialNumber", std::move(serial));
  }
  if (node.gamepad >= 0) {
    pad_properties(info, settings, props);
    unsigned level = (info.flags >> 16) & 255;
    if (level && level <= 101) {
      Value battery;
      battery.t = Value::kNumber;
      battery.num = level - 1;
      props.dict.emplace_back("BatteryLevel", std::move(battery));
    }
    return;
  }
  if (node.mouse >= 0) {
    unsigned count = (info.flags >> 8) & 15;
    if (!count || count > 8) return;
    bool wheel = info.flags & 0x20, pan = info.flags & 0x40;
    set_prop(props, "HIDPointerButtonCount", make_num(count, 32));
    set_prop(props, "SupportedHIDEventMask", make_num((1 << 17) | (wheel || pan ? 1 << 6 : 0)));
    for (auto& [key, collection] : props.dict) {
      if (key != "RelativePointer" && key != "Scroll") continue;
      for (auto& [name, elements] : collection.dict) {
        if (name != "Elements") continue;
        std::erase_if(elements.arr, [&](const Value& element) {
          const Value* page = element.get("UsagePage"), *usage = element.get("Usage");
          if (!page || !usage) return false;
          if (page->num == 9) return usage->num > count;
          if (page->num == 1 && usage->num == 0x38) return !wheel;
          return page->num == 12 && usage->num == 0x238 && !pan;
        });
      }
    }
    return;
  }
  Value globe;
  globe.t = Value::kBool;
  globe.b = info.flags & 2;
  props.dict.emplace_back("SupportsGlobeKey", std::move(globe));
  Value modifiers;
  modifiers.t = Value::kNumber;
  modifiers.bits = 32;
  modifiers.num = keyboard_modifiers(info.flags);
  props.dict.emplace_back("HIDKeyboardSupportedModifiers", std::move(modifiers));
}

bool motion_sensor_rate_override(int node, uint32_t* out_us);
bool motion_sensor_is_fastpath(int node);

struct GpuBusyCache {
  shm::Lock lock;
  GpuBusyState state;
};
GpuBusyCache* g_gpu_busy;

uint64_t cached_gpu_utilization(const GpuBusyState& state, uint64_t now_ns) {
  static constexpr uint64_t kStaleSampleExpiryNs = 1'000'000'000ULL;
  if (!state.has_valid) return 0;
  if (now_ns >= state.last_valid_ns && now_ns - state.last_valid_ns >= kStaleSampleExpiryNs) {
    return 0;
  }
  return state.last_util;
}

bool read_kgsl_gpubusy(char* buf, size_t size, void*) {
  if (!buf || size < 2) return false;
  int fd = ::open("/sys/class/kgsl/kgsl-3d0/gpubusy", O_RDONLY | O_CLOEXEC);
  if (fd < 0) return false;
  ssize_t n = ::read(fd, buf, size - 1);
  ::close(fd);
  if (n <= 0) return false;
  buf[n] = '\0';
  return true;
}

uint64_t read_gpu_utilization(bool allow_sample) {
  if (!g_gpu_busy) return 0;
  shm::Hold hold(g_gpu_busy->lock);
  timespec ts{};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  const uint64_t now_ns =
      static_cast<uint64_t>(ts.tv_sec) * 1'000'000'000ULL + static_cast<uint64_t>(ts.tv_nsec);
  return iokit::sample_gpu_utilization(g_gpu_busy->state, now_ns, allow_sample, read_kgsl_gpubusy,
                                       nullptr);
}

constexpr char kUserLabel[] = "user.idroid.apfs-guest";
constexpr uint32_t kUserVolume = 7;

bool persona_label(const char* s) {
  for (int i = 0; i < 36; ++i) {
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (s[i] != '-') return false;
    } else if (!s[i] || !strchr("0123456789ABCDEFabcdef", s[i])) {
      return false;
    }
  }
  return true;
}

std::string user_label() {
  char label[36];
  if (lgetxattr(path::root(), kUserLabel, label, sizeof label) != 36 || !persona_label(label)) return {};
  return std::string(label, sizeof label);
}

std::string volume_label(const Node& n) {
  if (n.cls != "AppleAPFSVolume" || n.name != "Guest" || !identity::homeview()) return {};
  return user_label();
}

const Value& node_properties(int node, Value& snapshot, const uint32_t* generation = nullptr,
                             bool sample_gpu = true) {
  const Value& props = g_nodes[node].props;
  if (auto label = volume_label(g_nodes[node]); !label.empty()) {
    snapshot = props;
    Value name;
    name.t = Value::kString;
    name.s = label;
    set_prop(snapshot, "FullName", name);
    return snapshot;
  }
  if (g_nodes[node].name == "chosen") {
    if (const uint32_t mode = amfi::active_boot_mode(); mode != 0) {
      snapshot = props;
      Value v;
      v.t = Value::kData;
      v.s.resize(4);
      memcpy(v.s.data(), &mode, 4);
      set_prop(snapshot, "security-mode-change-enable", std::move(v));
      return snapshot;
    }
  }
  if (g_nodes[node].name == "options") {
    if (const uint32_t armed = amfi::armed_boot_mode(); armed != 0) {
      char buf[16];
      const int n = snprintf(buf, sizeof buf, "%u", armed);
      if (n > 0 && static_cast<size_t>(n) < sizeof buf) {
        snapshot = props;
        Value v;
        v.t = Value::kData;
        v.s.assign(buf, static_cast<size_t>(n));
        set_prop(snapshot, "security-mode-change-enable", std::move(v));
        return snapshot;
      }
    }
  }
  uint32_t rate_us = 0;
  const bool has_rate = motion_sensor_rate_override(node, &rate_us);
  const bool is_fastpath = motion_sensor_is_fastpath(node);
  if (has_rate || is_fastpath) {
    snapshot = props;
    if (has_rate) set_prop(snapshot, "ReportInterval", make_num(rate_us, 64));
    if (is_fastpath) set_prop(snapshot, "QueueSize", make_num(0x10000 - 12 - 28, 32));
    return snapshot;
  }
  if (g_nodes[node].cls == "RgfxAccelerator") {
    const uint64_t util = read_gpu_utilization(sample_gpu);
    Value stats;
    stats.t = Value::kDict;
    Value v;
    v.t = Value::kNumber;
    v.num = util;
    stats.dict.emplace_back("Device Utilization %", std::move(v));
    snapshot = props;
    snapshot.dict.emplace_back("PerformanceStatistics", std::move(stats));
    return snapshot;
  }
  if (g_nodes[node].cls == "IOBlockStorageDriver") {
    auto& io = proc::transfers();
    Value stats;
    stats.t = Value::kDict;
    auto counter = [&](const char* key, uint64_t value) {
      Value v;
      v.t = Value::kNumber;
      v.num = value;
      stats.dict.emplace_back(key, std::move(v));
    };
    counter("Operations (Read)", io.reads.load());
    counter("Operations (Write)", io.writes.load());
    counter("Bytes (Read)", io.read_bytes.load());
    counter("Bytes (Write)", io.written_bytes.load());
    snapshot = props;
    snapshot.dict.emplace_back("Statistics", std::move(stats));
    return snapshot;
  }
  if (conforms(g_nodes[node], "IOHIDSystem") && g_inputs) {
    HidParams hp;
    {
      shm::Hold hold(g_inputs->lock);
      hp = g_inputs->hid_params;
    }
    bool any = false;
    for (bool s : hp.set) any |= s;
    if (any) {
      snapshot = props;
      Value* params = nullptr;
      for (auto& kv : snapshot.dict) {
        if (kv.first == "HIDParameters" && kv.second.t == Value::kDict) {
          params = &kv.second;
          break;
        }
      }
      if (!params) {
        Value d;
        d.t = Value::kDict;
        snapshot.dict.emplace_back("HIDParameters", std::move(d));
        params = &snapshot.dict.back().second;
      }
      for (size_t i = 0; i < HidParams::kCount; ++i) {
        if (!hp.set[i]) continue;
        set_prop(*params, kHidAccelKeys[i], make_num(static_cast<uint64_t>(hp.values[i]), 64));
      }
      for (size_t i = 0; i < HidParams::kCount; ++i) {
        if (!hp.set[i]) continue;
        set_prop(snapshot, kHidAccelKeys[i], make_num(static_cast<uint64_t>(hp.values[i]), 64));
      }
      return snapshot;
    }
  }
  if (conforms(g_nodes[node], "IOHIDEventService") && !g_nodes[node].hotplug() && g_inputs) {
    const Value* page = props.get("PrimaryUsagePage");
    const Value* usage = props.get("PrimaryUsage");
    if (page && usage && page->num == kUsagePageGenericDesktop && usage->num == 0x02) {
      HidParams hp;
      {
        shm::Hold hold(g_inputs->lock);
        hp = g_inputs->hid_params;
      }
      if (hp.set[0] || hp.set[4]) {
        snapshot = props;
        if (hp.set[0])
          set_prop(snapshot, kHidAccelKeys[0], make_num(static_cast<uint64_t>(hp.values[0]), 64));
        if (hp.set[4])
          set_prop(snapshot, kHidAccelKeys[4], make_num(static_cast<uint64_t>(hp.values[4]), 64));
        return snapshot;
      }
    }
  }
  if (node != g_battery && !g_nodes[node].hotplug()) return props;
  snapshot = props;
  if (node == g_battery) {
    read_battery(snapshot);
    return snapshot;
  }
  input_properties(g_nodes[node], snapshot, generation);
  return snapshot;
}

bool conforms(const Node& n, const std::string& cls) {
  for (const auto& c : n.chain)
    if (c == cls) return true;
  return n.cls == cls;
}

int plane_bit(const std::string& plane) { return plane == "IODeviceTree" ? 2 : 1; }

int registered_plane_bit(const std::string& plane) {
  if (plane == "IOService") return 1;
  if (plane == "IODeviceTree") return 2;
  return 0;
}

std::vector<int> children_in(int i, int bit) {
  std::vector<int> r;
  for (int c : g_nodes[i].children)
    if ((g_nodes[c].planes & bit) && published(g_nodes[c])) r.push_back(c);
  return r;
}

const std::string& effective_name(const Node& n, std::string& storage) {
  storage = volume_label(n);
  return storage.empty() ? n.name : storage;
}

bool name_matches(const Node& n, const std::string& want) {
  std::string storage;
  const auto& name = effective_name(n, storage);
  if (name == want) return true;
  size_t at = want.find('@');
  if (at != std::string::npos && name == want.substr(0, at)) return true;
  if (const Value* c = n.props.get("compatible")) {
    const std::string& s = c->s;
    for (size_t p = 0; p < s.size();) {
      size_t e = s.find('\0', p);
      if (e == std::string::npos) e = s.size();
      if (s.compare(p, e - p, want) == 0) return true;
      p = e + 1;
    }
  }
  if (const Value* nm = n.props.get("name")) {
    std::string s = nm->s;
    while (!s.empty() && s.back() == 0) s.pop_back();
    if (s == want) return true;
  }
  return false;
}

int from_path(const std::string& path) {
  std::string plane = "IOService", rest = path;
  size_t colon = path.find(':');
  if (colon != std::string::npos) {
    plane = path.substr(0, colon);
    rest = path.substr(colon + 1);
  }
  if (plane == "IOPower") {
    std::string last = rest.substr(rest.rfind('/') + 1);
    std::string storage;
    for (size_t k = 0; k < g_nodes.size(); ++k)
      if ((g_nodes[k].planes & 1) && (effective_name(g_nodes[k], storage) == last || g_nodes[k].cls == last) && published(g_nodes[k]))
        return static_cast<int>(k);
    return -1;
  }
  int bit = plane_bit(plane);
  int cur = bit == 2 ? g_dt_root : 0;
  if (cur < 0) return -1;
  if (bit == 1 && (rest.empty() || rest == "/")) {
    for (int c : children_in(cur, bit)) {
      for (const auto& cls : g_nodes[c].chain) {
        if (cls == "IOPlatformExpertDevice") return c;
      }
    }
    return cur;
  }
  if (bit == 2 && !rest.empty() && rest[0] != '/') {
    rest = "/" + rest;
  }
  size_t p = 0;
  while (p < rest.size()) {
    while (p < rest.size() && rest[p] == '/') ++p;
    if (p >= rest.size()) break;
    size_t e = rest.find('/', p);
    std::string comp = rest.substr(p, e == std::string::npos ? std::string::npos : e - p);
    p = e == std::string::npos ? rest.size() : e;
    int found = -1;
    for (int c : children_in(cur, bit))
      if (name_matches(g_nodes[c], comp) || g_nodes[c].cls == comp) { found = c; break; }
    if (found < 0) return -1;
    cur = found;
  }
  return cur;
}

std::string path_of(int i, const std::string& plane) {
  int bit = plane_bit(plane);
  std::vector<std::string> comps;
  int stop = bit == 2 ? g_dt_root : 0;
  std::string storage;
  for (int c = i; c >= 0 && c != stop; c = g_nodes[c].parent) comps.push_back(effective_name(g_nodes[c], storage));
  std::string r = plane + ":";
  if (comps.empty()) return r + "/";
  for (auto it = comps.rbegin(); it != comps.rend(); ++it) r += "/" + *it;
  return r;
}

bool matches(int i, const Value& m);

bool prop_match(const Value& props, const Value& want) {
  for (const auto& kv : want.dict) {
    const Value* have = props.get(kv.first.c_str());
    if (!have || !equal(*have, kv.second)) return false;
  }
  return true;
}

bool matches(int i, const Value& m) {
  const Node& n = g_nodes[i];
  if (n.cls == "RgfxAccelerator" && gpu::kept_from_here()) return false;
  if (!published(n)) return false;
  if (const Value* v = m.get("IOProviderClass"))
    if (!conforms(n, v->s)) return false;
  if (const Value* v = m.get("IOClass"))
    if (!conforms(n, v->s)) return false;
  if (const Value* v = m.get("IONameMatch")) {
    bool any = false;
    if (v->t == Value::kString) any = name_matches(n, v->s);
    for (const auto& x : v->arr) any = any || name_matches(n, x.s);
    if (!any) return false;
  }
  Value snapshot;
  const Value& props = node_properties(i, snapshot, nullptr, false);
  if (const Value* v = m.get("IOPropertyMatch")) {
    if (v->t == Value::kDict && !prop_match(props, *v)) return false;
    if (v->t == Value::kArray) {
      bool any = false;
      for (const auto& x : v->arr) any = any || prop_match(props, x);
      if (!any) return false;
    }
  }
  if (const Value* v = m.get("IOPropertyExistsMatch")) {
    if (v->t == Value::kString && !props.get(v->s.c_str())) return false;
  }
  if (const Value* v = m.get("IOPathMatch"))
    if (from_path(v->s) != i) return false;
  if (const Value* v = m.get("IORegistryEntryID"))
    if (v->num != registry_id(object_data(i))) return false;
  if (const Value* v = m.get("IOParentMatch"))
    if (n.parent < 0 || !matches(n.parent, *v)) return false;
  if (const Value* v = m.get("IOResourceMatch")) {
    int res = -1;
    for (size_t k = 0; k < g_nodes.size(); ++k)
      if (g_nodes[k].cls == "IOResources") res = static_cast<int>(k);
    if (res < 0 || !g_nodes[res].props.get(v->s.c_str())) return false;
  }
  static const char* const kSpecial[] = {
      "IOProviderClass", "IOClass", "IONameMatch", "IOPropertyMatch", "IOPropertyExistsMatch",
      "IOPathMatch", "IORegistryEntryID", "IOParentMatch", "IOResourceMatch", "IOMatchCategory",
      "IOProbeScore", "IOKitDebug", "IOUserClientClass", "IOMatchedPersonality", "IONameMatched",
      "IOMatchedAtBoot", "IOServiceMatchDeferred"};
  for (const auto& kv : m.dict) {
    bool special = false;
    for (const char* k : kSpecial) special = special || kv.first == k;
    if (special) continue;
    if (kv.first == "IOLocationMatch") return false;
    const char* key = kv.first == "IOBSDName" ? "BSD Name" : kv.first.c_str();
    const Value* have = props.get(key);
    if (!have || !equal(*have, kv.second)) return false;
  }
  return true;
}

bool match_object(int i, const Value& m, uint64_t& data) {
  data = object_data(i);
  return matches(i, m) && current_input(g_nodes[i], static_cast<uint32_t>(data >> 32));
}

std::vector<uint64_t> match_all(const Value& m) {
  std::vector<uint64_t> r;
  uint64_t data;
  for (size_t i = 0; i < g_nodes.size(); ++i)
    if (match_object(static_cast<int>(i), m, data)) r.push_back(data);
  return r;
}

struct Iterator {
  std::vector<uint64_t> items;
  size_t pos = 0;
  bool live = false;

  explicit Iterator(std::vector<uint64_t> objects) : items(std::move(objects)) {}
};
ObjectList<Iterator> g_iters;
std::mutex g_iter_lock;
struct AcmState {
  shm::Lock lock;
  acm::SharedContexts contexts;
};
AcmState* g_acm;
struct NotificationHeader {
  uint32_t size, type;
  uint64_t refs[8];
};
struct Matching {
  uint64_t notifier;
  size_t iterator;
  NotificationHeader header;
  Value filter;
};
struct Interest {
  uint64_t notifier;
  int node;
  NotificationHeader header;
};
std::vector<Matching> g_matching;
std::vector<Interest> g_interest;

void service_changed(int node, bool attached) {
  std::erase_if(g_matching, [&](Matching& m) {
    Iterator& it = *g_iters.at(m.iterator);
    if (!ipc::io_interest_alive(m.notifier)) {
      it = Iterator({});
      return true;
    }
    if ((m.header.type == 102) == attached || !matches(node, m.filter)) return false;
    bool wake = it.items.empty();
    uint64_t data = object_data(node);
    if (std::find(it.items.begin() + it.pos, it.items.end(), data) == it.items.end()) it.items.push_back(data);
    if (wake && !ipc::io_interest_notify(m.notifier, 53, &m.header, sizeof m.header)) {
      it = Iterator({});
      return true;
    }
    return false;
  });
  if (attached) return;
  std::erase_if(g_interest, [&](Interest& c) {
    if (c.node != node) return false;
    struct __attribute__((packed)) {
      NotificationHeader header;
      uint32_t message;
      uint64_t argument;
    } body{c.header, 0xe0000010 , 0};
    ipc::io_interest_notify(c.notifier, 53, &body, sizeof body);
    return true;
  });
}
struct CarTouchConn {
  int source = 0;
  carplay::TouchLayout layout{};
  carplay::TouchTracker tracker{};
};
struct CarButtonConn {
  int owner_gen = 0;
  carplay::ButtonLayout layout{};
  carplay::ButtonState state{};
};
struct Connection {
  int node;
  uint32_t type;
  uint32_t generation = 0;
  bool home_button = false;
  int user_pointer_source = 0;
  std::unique_ptr<CarTouchConn> car_touch = nullptr;
  std::unique_ptr<CarButtonConn> car_buttons = nullptr;
  uint64_t report_queue = 0;
  uint32_t* fast_path = nullptr;
  int package_fd = -1;
};
ObjectList<Connection> g_conns;
std::mutex g_user_device_lock;

std::mutex g_package_locks[16];
std::mutex& package_lock(uint64_t connection) { return g_package_locks[connection % 16]; }

void close_package(Connection& c) {
  if (c.package_fd >= 0) close(c.package_fd);
  c.package_fd = -1;
}

constexpr uint32_t kHidFastPathClientType = 2;
constexpr uint64_t kFastPathBytes = 0x10000;

void release_fast_path(Connection& c) {
  if (!c.fast_path) return;
  vm::deallocate(reinterpret_cast<uint64_t>(c.fast_path), kFastPathBytes);
  c.fast_path = nullptr;
}

uint32_t object_port(int node) {
  if (node < 0) return 0;
  return ipc::io_object_port(object_data(node));
}

uint32_t iterator_port(const std::vector<int>& nodes) {
  std::vector<uint64_t> objects;
  objects.reserve(nodes.size());
  for (int node : nodes) objects.push_back(object_data(node));
  return ipc::kobject_port(Kobj::kIoIterator, g_iters.add(std::move(objects)));
}

class Reader {
 public:
  explicit Reader(const Request& rq) : p_(rq.data), end_(rq.data + rq.data_size) {}
  uint32_t u32() { uint32_t v; memcpy(&v, p_, 4); p_ += 4; return v; }
  uint64_t u64() { uint64_t v; memcpy(&v, p_, 8); p_ += 8; return v; }
  std::string cstr() {
    if (end_ - p_ < 8) { p_ = end_; return {}; }
    u32();
    uint32_t n = u32();
    const uint64_t padded = (uint64_t{n} + 3) & ~uint64_t{3};
    if (static_cast<uint64_t>(end_ - p_) < n) { p_ = end_; return {}; }
    std::string s(reinterpret_cast<const char*>(p_), n);
    p_ += padded <= static_cast<uint64_t>(end_ - p_) ? padded : static_cast<uint64_t>(end_ - p_);
    while (!s.empty() && s.back() == 0) s.pop_back();
    return s;
  }
  std::string inband() {
    if (end_ - p_ < 4) { p_ = end_; return {}; }
    uint32_t n = u32();
    const uint64_t padded = (uint64_t{n} + 3) & ~uint64_t{3};
    if (static_cast<uint64_t>(end_ - p_) < n) { p_ = end_; return {}; }
    std::string s(reinterpret_cast<const char*>(p_), n);
    p_ += padded <= static_cast<uint64_t>(end_ - p_) ? padded : static_cast<uint64_t>(end_ - p_);
    return s;
  }
  void scalars(std::span<uint64_t> values) {
    if (!values.empty()) memcpy(values.data(), p_, values.size_bytes());
    p_ += values.size_bytes();
  }

  bool interest(std::string& type, uint64_t (&refs)[8], bool wide) {
    if (end_ - p_ < 8) return false;
    const uint32_t offset = u32();
    const uint32_t size = u32();
    const uint64_t padded = (uint64_t{size} + 3) & ~uint64_t{3};
    if (offset || !size || padded + 4 > static_cast<uint64_t>(end_ - p_) || p_[size - 1] != 0)
      return false;
    type.assign(reinterpret_cast<const char*>(p_), size - 1);
    p_ += padded;
    return references(refs, wide);
  }

  bool references(uint64_t (&refs)[8], bool wide) {
    if (end_ - p_ < 4) return false;
    const uint32_t count = u32();
    const uint32_t width = wide ? sizeof(uint64_t) : sizeof(uint32_t);
    if (count > std::size(refs) || end_ - p_ < count * width) return false;
    for (uint32_t i = 0; i < count; ++i) refs[i] = wide ? u64() : u32();
    return true;
  }

 private:
  const uint8_t* p_;
  const uint8_t* end_;
};

bool parse_matching(const std::string& s, Value* m, bool surface = false) {
  if (!s.empty() && (static_cast<uint8_t>(s[0]) == 0xd3 || static_cast<uint8_t>(s[0]) == 0xd4))
    return BinParser(reinterpret_cast<const uint8_t*>(s.data()), s.size()).parse(m);
  return XmlParser(s, surface).parse(m);
}

std::string describe(const Value& m) {
  std::string x;
  xml(x, m);
  return x.size() > 300 ? x.substr(0, 300) + "..." : x;
}

bool prop_bytes(const Value& v, std::string* out) {
  switch (v.t) {
    case Value::kData: *out = v.s; return true;
    case Value::kString: *out = v.s; out->push_back(0); return true;
    case Value::kNumber: out->assign(reinterpret_cast<const char*>(&v.num), v.bits <= 32 ? 4 : 8); return true;
    case Value::kBool: out->assign(v.b ? "Yes\0" : "No\0", v.b ? 4 : 3); return true;
    default: return false;
  }
}

thread_local std::vector<uint8_t> g_ool;

void ool_reply(ReplySpec& out, const std::vector<uint8_t>& bytes) {
  g_ool = bytes;
  out.has_ool = true;
  out.ool = g_ool.data();
  out.ool_len = static_cast<uint32_t>(g_ool.size());
}

bool data_queue_put(uint32_t* queue, uint32_t capacity, uint32_t port, const void* data, uint32_t size) {
  uint32_t head = __atomic_load_n(&queue[1], __ATOMIC_ACQUIRE);
  uint32_t tail = __atomic_load_n(&queue[2], __ATOMIC_ACQUIRE);
  uint8_t* entries = reinterpret_cast<uint8_t*>(queue + 3);
  uint32_t entry = size + 4, new_tail;
  if (tail >= head) {
    if (tail + entry <= capacity) {
      memcpy(entries + tail, &size, 4);
      memcpy(entries + tail + 4, data, size);
      new_tail = tail + entry;
    } else if (head > entry) {
      memcpy(entries, &size, 4);
      if (capacity - tail >= 4) memcpy(entries + tail, &size, 4);
      memcpy(entries + 4, data, size);
      new_tail = entry;
    } else {
      return false;
    }
  } else if (head - tail > entry) {
    memcpy(entries + tail, &size, 4);
    memcpy(entries + tail + 4, data, size);
    new_tail = tail + entry;
  } else {
    return false;
  }
  __atomic_store_n(&queue[2], new_tail, __ATOMIC_RELEASE);
  if (tail == __atomic_load_n(&queue[1], __ATOMIC_ACQUIRE)) {
    uint32_t msg[6] = {20 , 24, port, 0, 0, 0};
    ipc::kernel_send(port, 20, reinterpret_cast<const uint8_t*>(msg), sizeof msg);
  }
  return true;
}

struct FrontBuffer {
  std::mutex lock;
  uint32_t id = 0;
  hostlink::Picture picture{};
  bool retired = false;
  bool missed_scan = false;
};
FrontBuffer g_front;
std::atomic<uint32_t>* g_shared_front = nullptr;
thread_local uint32_t t_front_read = 0;

bool front_lock(hostlink::Picture* out) {
  uint32_t id;
  {
    std::lock_guard<std::mutex> hold(g_front.lock);
    id = g_front.id;
    iosurface::Props lay;
    void* base = nullptr;
    if (!id) {
      if (g_front.retired) g_front.missed_scan = true;
      return false;
    }
    if (!iosurface::hold(id, &lay, &base)) return false;
    *out = g_front.picture;
  }
  t_front_read = id;
  iosurface::cpu_reads(id);
  return true;
}
void front_unlock() {
  if (t_front_read) iosurface::unhold(t_front_read);
  t_front_read = 0;
}

void retire_front() {
  if (g_shared_front) g_shared_front->store(0);
  uint32_t old = 0;
  {
    std::lock_guard<std::mutex> hold(g_front.lock);
    old = g_front.id;
    g_front.id = 0;
    g_front.picture = {};
    if (old) g_front.retired = true;
  }
  if (old) iosurface::unhold(old);
}

std::atomic<bool> g_front_on_host{false};
std::atomic<bool> g_host_layer_up{true};
std::atomic<bool> g_link_took_over{false};
std::atomic<uint64_t> g_host_refused_ms{0};
constexpr uint64_t kHostRefusedGraceMs = 100;

uint64_t frames_now_ns() {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<uint64_t>(ts.tv_sec) * 1000000000ull + static_cast<uint64_t>(ts.tv_nsec);
}
uint64_t frames_now_ms() { return frames_now_ns() / 1000000; }

constexpr uint32_t kFrameInfoType = 3;
constexpr uint32_t kFrameInfoQueueBytes = 0x4000;
constexpr uint32_t kFrameInfoQueueSize = kFrameInfoQueueBytes - 12 - 28;
constexpr const char* kFrameInfoNames[] = {"Presentation_time", "Requested_presentation"};
constexpr uint32_t kFrameInfoCount = sizeof kFrameInfoNames / sizeof kFrameInfoNames[0];
constexpr uint32_t kFramePresentation = 1u << 0, kFrameRequested = 1u << 1;

struct FrameInfo {
  FramePhase phase;
  FramePace pace;
  std::mutex lock;
  uint32_t* queue = nullptr;
  uint32_t notify_port = 0;
  uint32_t mask = 0;
  bool on = false;
  bool carried = false;
  bool untold = false;
  struct Asked {
    uint32_t swap;
    uint64_t requested;
  } asked[64] = {};
  uint32_t asked_next = 0;
  static constexpr uint32_t kLeads = 15;
  uint64_t leads[kLeads] = {};
  uint32_t lead_count = 0;
  uint64_t lead_ns = 0;
  uint64_t told = 0;
  uint64_t glass_ns = 0;
};
FrameInfo g_frame_info;

bool frame_info_told() { return gpu::has_host() && !gpu::kept_from_here(); }

bool frame_info_untold() {
  std::lock_guard<std::mutex> hold(g_frame_info.lock);
  return g_frame_info.untold;
}

void frame_info_asked(uint32_t swap, uint64_t requested) {
  FrameInfo& f = g_frame_info;
  std::lock_guard<std::mutex> hold(f.lock);
  if (!f.on) return;
  f.asked[f.asked_next++ % (sizeof f.asked / sizeof f.asked[0])] = {swap, requested};
}

uint64_t mach_time_of(uint64_t ns) {
  const uint64_t now_ns = frames_now_ns();
  const uint64_t now = commpage::absolute_time();
  const uint64_t apart = now_ns > ns ? now_ns - ns : ns - now_ns;
  const uint64_t ticks = apart * commpage::kTimebaseDenom / commpage::kTimebaseNumer;
  return now_ns > ns ? (now > ticks ? now - ticks : 0) : now + ticks;
}

uint64_t ns_of_mach_time(uint64_t mach) {
  const uint64_t now_ns = frames_now_ns();
  const uint64_t now = commpage::absolute_time();
  const uint64_t apart = now > mach ? now - mach : mach - now;
  const uint64_t ns = apart * commpage::kTimebaseNumer / commpage::kTimebaseDenom;
  return now > mach ? (now_ns > ns ? now_ns - ns : 0) : now_ns + ns;
}

uint64_t frame_info_asked_glass(uint64_t requested, uint64_t period_ns, uint64_t* lead_ns) {
  FrameInfo& f = g_frame_info;
  std::lock_guard<std::mutex> hold(f.lock);
  if (!f.on || !requested || !period_ns || !f.lead_ns || !f.glass_ns) return 0;
  const uint64_t lead = g_glass_lead_us >= 0 ? static_cast<uint64_t>(g_glass_lead_us) * 1000 : f.phase.lead(f.lead_ns);
  uint64_t asked = ns_of_mach_time(requested) + lead;
  const uint64_t now_ns = frames_now_ns();
  if (now_ns < f.glass_ns + 500000000ull && asked + period_ns / 2 > f.glass_ns) {
    const uint64_t refreshes = (asked + period_ns / 2 - f.glass_ns) / period_ns;
    asked = f.glass_ns + refreshes * period_ns;
  }
  *lead_ns = f.lead_ns;
  return asked;
}

void frame_info_tell(uint32_t swap, uint64_t glass_ns, uint64_t lead_ns, uint64_t budget = 0,
                     uint64_t delivery = 0) {
  FrameInfo& f = g_frame_info;
  std::lock_guard<std::mutex> hold(f.lock);
  if (!f.on || !f.queue || !f.notify_port || !f.mask) return;
  const uint64_t hz = hostlink::g_refresh_hz > 0 ? static_cast<uint64_t>(hostlink::g_refresh_hz) : 60;
  const uint64_t now = commpage::absolute_time();
  uint64_t when;
  if (glass_ns) {
    f.glass_ns = glass_ns;
    if (lead_ns && lead_ns < 100000000ull) {
      f.leads[f.lead_count++ % FrameInfo::kLeads] = lead_ns;
      uint64_t sorted[FrameInfo::kLeads];
      const uint32_t n = std::min(f.lead_count, FrameInfo::kLeads);
      std::copy(f.leads, f.leads + n, sorted);
      std::nth_element(sorted, sorted + n / 2, sorted + n);
      const uint64_t median = sorted[n / 2];
      const uint64_t moved = median > f.lead_ns ? median - f.lead_ns : f.lead_ns - median;
      if (f.lead_count <= FrameInfo::kLeads || moved > 1000000000ull / hz / 16) f.lead_ns = median;
    }
    if (g_frame_pace) {
      const uint64_t period = 1000000000ull / hz;
      const uint64_t interval = budget >> 32;
      const int32_t slack = static_cast<int32_t>(budget);
      const bool valid = interval && interval + period / 20 >= period && interval <= period + period / 20;
      f.pace.shown(swap, glass_ns, delivery >> 32, static_cast<uint32_t>(delivery), valid, slack);
      if (g_adaptive_phase && g_glass_lead_us < 0)
        f.phase.observe(glass_ns, period, f.lead_ns, slack, valid);
      if (log_on(Log::kFrames))
        logf("frame phase: swap %u slack %d us period %llu us valid %d transit %u us age %u us gpu_lead %u us", swap,
             slack / 1000, (unsigned long long)interval / 1000, valid, static_cast<uint32_t>(delivery) / 1000,
             static_cast<uint32_t>(delivery >> 32) / 1000, static_cast<uint32_t>(f.pace.gpu_lead_ns() / 1000));
    }
    const uint64_t lead = g_glass_lead_us >= 0 ? static_cast<uint64_t>(g_glass_lead_us) * 1000 : f.phase.lead(f.lead_ns);
    when = mach_time_of(glass_ns > lead ? glass_ns - lead : glass_ns);
    if (when > now) when = now;
  } else {
    const uint64_t interval = commpage::kFrequency / hz;
    when = f.told + (now > f.told ? now - f.told : 0) / interval * interval;
  }
  if (when < f.told) when = f.told;
  f.told = when;
  uint64_t requested = 0;
  for (const FrameInfo::Asked& a : f.asked)
    if (a.swap == swap) requested = a.requested;
  uint64_t words[2 + kFrameInfoCount] = {0, swap};
  uint32_t n = 2;
  if (f.mask & kFramePresentation) words[0] |= kFramePresentation, words[n++] = when;
  if ((f.mask & kFrameRequested) && requested) words[0] |= kFrameRequested, words[n++] = requested;
  if (log_on(Log::kFrames))
    logf("frame info: swap %u on the glass %lld us ago (lead %llu us, measured %llu), asked for %lld us after",
         swap, (long long)(now - when) * 1000000 / (long long)commpage::kFrequency,
         (unsigned long long)(!glass_ns ? 0 : g_glass_lead_us >= 0 ? g_glass_lead_us : f.phase.lead(f.lead_ns) / 1000),
         (unsigned long long)lead_ns / 1000,
         requested ? ((long long)requested - (long long)when) * 1000000 / (long long)commpage::kFrequency : 0);
  data_queue_put(f.queue, kFrameInfoQueueSize, f.notify_port, words, n * 8);
}

void* carry_frame_info(void*) {
  int link = -1;
  unsigned feedback = g_frame_pace ? gpulink::kTransit : 0;
  if (g_frame_pace && g_adaptive_phase && g_glass_lead_us < 0) feedback |= gpulink::kTimeline;
  for (;;) {
    gpu::Shown shown[gpulink::kShownMax];
    const int n = gpu::shown(&link, shown, gpulink::kShownMax, 1000, feedback);
    if (n < 0) {
      if (link >= 0) close(link);
      link = -1;
      if (n == -2) {
        std::lock_guard<std::mutex> hold(g_frame_info.lock);
        g_frame_info.untold = true;
        return nullptr;
      }
      std::this_thread::sleep_for(std::chrono::seconds(1));
      continue;
    }
    for (int i = 0; i < n; ++i) {
      const auto& s = shown[i];
      frame_info_tell(s.swap, s.glass_ns, s.lead_ns, s.budget, s.delivery);
    }
  }
  return nullptr;
}

void frame_info_enable(bool on) {
  FrameInfo& f = g_frame_info;
  std::lock_guard<std::mutex> hold(f.lock);
  if (!on) {
    f.phase = {};
    f.pace = {};
  }
  f.on = on;
  if (!on || f.carried || !frame_info_told()) return;
  pthread_t thread;
  if (create_host_thread(&thread, nullptr, carry_frame_info, nullptr) != 0) {
    logf("ikernel: no thread for the display's frame info (errno %d)", errno);
    return;
  }
  pthread_detach(thread);
  f.carried = true;
}

struct SwapEvent {
  uint64_t name;
  uint64_t value;
};
struct SwapLayer {
  uint32_t surface;
  uint32_t src[4], dst[4];
  std::shared_ptr<void> held;
  bool ycbcr = false;
  bool presentable = false;
};
struct Swap {
  uint32_t id = 0;
  uint32_t surface = 0;
  std::vector<SwapLayer> layers;
  std::vector<SwapEvent> waits, signals;
  uint64_t queued_ns = 0;
  uint64_t requested = 0;
  uint64_t seq = 0;
  bool blank = false;
  bool held = false;
  bool presentable = false;
};
constexpr uint32_t kSwapWaitMs = 1000;
constexpr size_t kSwapsPending = 2;

struct PictureRows {
  uint64_t first = 0, stride = 0;
  bool xr = false;
};

bool plane_fits(uint64_t offset, uint64_t stride, uint32_t h, uint64_t row_bytes, uint64_t alloc_size) {
  uint64_t tail_rows = 0;
  return stride >= row_bytes && !__builtin_mul_overflow(uint64_t{h - 1}, stride, &tail_rows) &&
         offset <= alloc_size && tail_rows <= alloc_size - offset &&
         row_bytes <= alloc_size - offset - tail_rows;
}

bool picture_rows(const iosurface::Props& lay, PictureRows* rows) {
  const uint32_t w = static_cast<uint32_t>(lay.width), h = static_cast<uint32_t>(lay.height);
  if (!w || !h || w > 8192 || h > 8192 || lay.element_width != 1 || lay.element_height != 1)
    return false;
  const bool rgba16f = lay.pixel_format == 0x52476841 && lay.bytes_per_element == 8;
  const iosurface::Plane& colour = lay.planes[0];
  const iosurface::Plane& alpha = lay.planes[1];
  const bool xr = lay.pixel_format == 0x62336138 && lay.plane_count == 2 &&
                  colour.bytes_per_element == 4 && colour.element_width == 1 &&
                  colour.element_height == 1 && colour.width >= w && colour.height >= h &&
                  alpha.bytes_per_element == 1 && alpha.element_width == 1 &&
                  alpha.element_height == 1 && alpha.width >= w && alpha.height >= h &&
                  plane_fits(alpha.offset, alpha.bytes_per_row, h, uint64_t{w}, lay.alloc_size);
  const uint64_t first = xr ? colour.offset : lay.offset;
  const uint64_t stride = xr ? colour.bytes_per_row : lay.bytes_per_row;
  const uint64_t bpp = rgba16f ? 8 : 4;
  const uint64_t row_bytes = uint64_t{w} * bpp;
  if (!((rgba16f || lay.bytes_per_element == 4) && (lay.plane_count == 0 || xr) &&
        (xr || lay.offset == 0) && plane_fits(first, stride, h, row_bytes, lay.alloc_size)))
    return false;
  *rows = {first, stride, xr};
  return true;
}

bool valid_picture_layout(const iosurface::Props& lay) {
  PictureRows rows;
  return picture_rows(lay, &rows);
}

bool prepare_picture(uint32_t swap_id, uint32_t surface_id, hostlink::Picture* picture) {
  iosurface::Props lay;
  void* base = nullptr;
  if (!iosurface::hold(surface_id, &lay, &base)) {
    ILOG(kMissing, "framebuffer: swap %u names surface %u, which does not exist", swap_id, surface_id);
    return false;
  }
  uint32_t w = static_cast<uint32_t>(lay.width), h = static_cast<uint32_t>(lay.height);
  const bool rgba16f = lay.pixel_format == 0x52476841 && lay.bytes_per_element == 8;
  PictureRows rows;
  if (!picture_rows(lay, &rows)) {
    ILOG(kMissing,
         "framebuffer: swap %u surface %u invalid layout (%ux%u, format %08x, bpe=%u, stride=%llu, planes=%u, elem=%ux%u, alloc=%llu)",
         swap_id, surface_id, w, h, lay.pixel_format, lay.bytes_per_element,
         static_cast<unsigned long long>(lay.bytes_per_row), lay.plane_count,
         lay.element_width, lay.element_height, static_cast<unsigned long long>(lay.alloc_size));
    iosurface::unhold(surface_id);
    return false;
  }
  if (rows.xr && !said_before(0x10B1A9E000000000ull | lay.pixel_format))
    logf("framebuffer: surface %u is two planes (format %08x), the panel link reads the colour one (%ux%u, %llu a row)",
         surface_id, lay.pixel_format, w, h, static_cast<unsigned long long>(rows.stride));
  *picture = {static_cast<const uint8_t*>(base) + rows.first, w, h, rows.stride, rgba16f, rows.xr};
  return true;
}

bool shared_front_lock(hostlink::Picture* out) {
  uint32_t id = g_shared_front->load();
  if (!id || !prepare_picture(0, id, out)) return false;
  if (g_shared_front->load() != id) {
    iosurface::unhold(id);
    return false;
  }
  t_front_read = id;
  iosurface::cpu_reads(id);
  return true;
}

void wait_failed(uint32_t id, const SwapEvent& e) {
  ILOG(kMissing, "framebuffer: swap %u is shown before its event %llu reached %llu", id,
       (unsigned long long)e.name, (unsigned long long)e.value);
}

void hide_host_layer() {
  g_host_refused_ms.store(0);
  if (!g_host_layer_up.exchange(false)) return;
  gpu::present_surface(0);
  hostlink::changed(true);
  g_link_took_over.store(true);
}

bool present(uint32_t swap_id, uint32_t surface_id, Swap* swap = nullptr, bool combine = false,
             uint64_t not_before_ns = 0, bool* hidden = nullptr, bool pace_hidden = false) {
  using Result = gpulink::SwapResult;
  if (hidden) *hidden = false;
  const bool changed = surface_id != g_front.id;
  hostlink::Picture picture{};
  const bool valid = surface_id && (!changed || prepare_picture(swap_id, surface_id, &picture));
  const uint64_t period_ns = hostlink::g_refresh_hz > 0 ? 1000000000ull / hostlink::g_refresh_hz : 0;
  Result result = Result::Separate;
  if (swap && valid && combine && swap->waits.size() == 1 && swap->signals.size() == 1) {
    const auto& w = swap->waits.front();
    const auto& s = swap->signals.front();
    result = gpu::swap_surface(surface_id, swap->queued_ns, period_ns, w.name, w.value, kSwapWaitMs, s.name, s.value,
                               swap_id, not_before_ns, hidden);
    if (result == Result::Unconfirmed) {
      if (g_shared_front) g_shared_front->store(0);
      uint32_t old;
      {
        std::lock_guard<std::mutex> hold(g_front.lock);
        old = g_front.id;
        g_front.id = 0;
        g_front.picture = {};
      }
      gpu::event_wait(w.name, w.value, kSwapWaitMs);
      gpu::present_surface(0);
      if (old) iosurface::unhold(old);
      if (changed) iosurface::unhold(surface_id);
      return false;
    }
    if (result == Result::WaitFailed) wait_failed(swap_id, w);
    if (result == Result::Released) {
      swap->signals.clear();
      static bool reported = false;
      if (!reported) {
        ILOG(kFrames, "framebuffer: GPU host combined wait, present and release");
        reported = true;
      }
    }
  }
  if (swap && result == Result::Separate) {
    for (const SwapEvent& e : swap->waits)
      if (!gpu::event_wait(e.name, e.value, kSwapWaitMs)) wait_failed(swap_id, e);
  }
  if (!valid) return false;
  if (g_shared_front) g_shared_front->store(surface_id);
  bool notify_missed = false;
  if (changed) {
    uint32_t old;
    {
      std::lock_guard<std::mutex> hold(g_front.lock);
      old = g_front.id;
      g_front.id = surface_id;
      g_front.picture = picture;
      g_front.retired = false;
      notify_missed = std::exchange(g_front.missed_scan, false);
    }
    if (old) iosurface::unhold(old);
  }
  hostlink::set_scanout(front_lock, front_unlock);
  if (notify_missed) hostlink::changed();
  bool copied = result == Result::Copied || result == Result::Released;
  bool on_host = copied || result == Result::Held;
  if (swap && (result == Result::Separate || result == Result::WaitFailed))
    on_host = gpu::present_surface(surface_id, &copied, swap->queued_ns, period_ns, swap_id, not_before_ns, hidden,
                                   pace_hidden);
  const bool was_on_host = g_front_on_host.exchange(on_host);
  if (on_host && hidden) *hidden = false;
  if (on_host) {
    g_host_layer_up.store(true);
    g_host_refused_ms.store(0);
  } else {
    if (swap && was_on_host) g_host_refused_ms.store(frames_now_ms());
    const uint64_t refused_ms = g_host_refused_ms.load();
    if (!swap || !refused_ms || frames_now_ms() - refused_ms >= kHostRefusedGraceMs) hide_host_layer();
  }
  if (!on_host) hostlink::changed();
  if (!on_host || frame_info_untold()) frame_info_tell(swap_id, 0, 0);
  return copied;
}

class Composer {
 public:
  static bool composes(const Swap& swap) {
    for (const SwapLayer& l : swap.layers)
      if (l.ycbcr) return true;
    return false;
  }

  uint32_t shown(const Swap& swap) {
    if (!composes(swap)) return swap.surface;
    std::lock_guard<std::mutex> hold(lock_);
    if (pid_ != getpid()) {
      pid_ = getpid();
      for (Target& t : targets_) t = {};
    }
    Target& t = targets_[next_];
    if (!t.id && !make(&t)) return swap.surface;
    next_ = (next_ + 1) % kTargets;
    iosurface::cpu_writes(t.id);
    bool first = true;
    for (const SwapLayer& l : swap.layers) {
      iosurface::Props lp;
      void* base;
      if (!iosurface::hold(l.surface, &lp, &base)) continue;
      if (!scaler::knows(lp)) {
        ILOG(kMissing, "framebuffer: swap %u layer surface %u of format %#x is not shown", swap.id, l.surface,
             lp.pixel_format);
        iosurface::unhold(l.surface);
        continue;
      }
      scaler::Rect from{float(l.src[0]), float(l.src[1]), float(l.src[2]), float(l.src[3])};
      if (!l.src[2] || !l.src[3]) from = {0, 0, float(lp.width), float(lp.height)};
      from.w = std::min(from.w, float(lp.width) - from.x), from.h = std::min(from.h, float(lp.height) - from.y);
      scaler::Box to{l.dst[0], l.dst[1], l.dst[2], l.dst[3]};
      if (!to.w || !to.h) to = {0, 0, uint32_t(t.p.width), uint32_t(t.p.height)};
      if (from.w > 0 && from.h > 0 && to.x < t.p.width && to.y < t.p.height) {
        to.w = std::min<uint32_t>(to.w, uint32_t(t.p.width) - to.x);
        to.h = std::min<uint32_t>(to.h, uint32_t(t.p.height) - to.y);
        iosurface::cpu_reads(l.surface);
        if (first) black_around(t, to);
        scaler::copy(lp, static_cast<const uint8_t*>(base), from, t.p, t.base, to, 0, !first);
        first = false;
      }
      iosurface::unhold(l.surface);
    }
    if (first) black_around(t, {0, 0, 0, 0});
    return t.id;
  }

 private:
  static constexpr int kTargets = 3;
  struct Target {
    uint32_t id = 0;
    iosurface::Props p{};
    uint8_t* base = nullptr;
  };

  static void black_around(const Target& t, scaler::Box inside) {
    const uint64_t row = t.p.width * 4;
    for (uint32_t y = 0; y < t.p.height; ++y) {
      uint8_t* r = t.base + t.p.offset + y * t.p.bytes_per_row;
      if (y < inside.y || y >= inside.y + inside.h || !inside.w) {
        memset(r, 0, row);
        continue;
      }
      memset(r, 0, uint64_t(inside.x) * 4);
      memset(r + uint64_t(inside.x + inside.w) * 4, 0, row - uint64_t(inside.x + inside.w) * 4);
    }
  }

  static bool make(Target* t) {
    iosurface::Props p{};
    p.width = kPanelWidth, p.height = kPanelHeight;
    p.pixel_format = 0x42475241;
    p.bytes_per_element = 4, p.element_width = 1, p.element_height = 1;
    std::vector<uint64_t> out;
    std::vector<uint8_t> reply;
    if (iosurface::method(0, {}, std::string(), &p, out, reply) || reply.size() < 0x1c) {
      ILOG(kMissing, "framebuffer: no surface to put a swap's layers together in");
      return false;
    }
    uint32_t id;
    memcpy(&id, reply.data() + 0x18, 4);
    void* base;
    if (!iosurface::hold(id, &t->p, &base)) return false;
    if (!scaler::knows(t->p)) {
      iosurface::unhold(id);
      return false;
    }
    t->id = id, t->base = static_cast<uint8_t*>(base);
    return true;
  }

  std::mutex lock_;
  int pid_ = 0;
  int next_ = 0;
  Target targets_[kTargets];
};
Composer g_composer;

std::mutex g_swaps_lock;
std::condition_variable g_swaps_changed;
std::deque<Swap> g_swaps;
int g_swaps_pid = 0;
std::atomic<bool> g_display_hidden{false};
uint64_t g_swap_enqueued = 0;
uint64_t g_swap_taken = 0;
uint64_t g_swap_done = 0;

size_t swaps_pending(uint64_t seq) {
  return (g_swap_taken > g_swap_done) +
         std::count_if(g_swaps.begin(), g_swaps.end(), [&](const Swap& s) { return s.seq && s.seq <= seq; });
}

void frames_note(uint64_t taken_ms, uint64_t queued_ms) {
  static uint64_t since = 0, shown = 0, queued = 0, waited = 0, longest = 0, last_queued = 0, last_shown = 0;
  static char each[900];
  static int each_len = 0;
  const uint64_t now = frames_now_ms();
  if (!since) since = now;
  ++shown;
  queued += taken_ms - queued_ms;
  waited += now - taken_ms;
  if (now - taken_ms > longest) longest = now - taken_ms;
  if (each_len < 880) {
    constexpr int kEachCap = static_cast<int>(sizeof each) - 1;
    int wrote = snprintf(each + each_len, sizeof each - each_len, " %s%llu+%llu",
                         queued_ms < last_shown ? "<" : "",
                         (unsigned long long)(last_queued ? queued_ms - last_queued : 0),
                         (unsigned long long)(now - queued_ms));
    if (wrote > 0) each_len = wrote >= kEachCap - each_len ? kEachCap : each_len + wrote;
  }
  last_queued = queued_ms, last_shown = now;
  if (now - since < 1000) return;
  logf("frames: %llu swaps in %llu ms; behind others %llu ms, for the picture %llu ms each (longest %llu);%s",
       (unsigned long long)shown, (unsigned long long)(now - since), (unsigned long long)(queued / shown),
       (unsigned long long)(waited / shown), (unsigned long long)longest, each);
  each_len = 0, each[0] = 0;
  since = now, shown = queued = waited = longest = 0;
}

bool is_eventless_swap(const Swap& swap) {
  return !swap.blank && swap.waits.empty() && swap.signals.empty();
}

bool swap_replaces_frame(const Swap& swap) {
  return swap.presentable || Composer::composes(swap);
}

void* show_swaps(void*) {
  pthread_setname_np(pthread_self(), "display-swap");
  setpriority(PRIO_PROCESS, 0, -8);
  constexpr uint64_t kHiddenRetryIntervalMs = 100;
  std::vector<SwapEvent> shown;
  bool settle = false;
  uint64_t last_present_ms = 0;
  auto mark_done = [&](uint64_t seq) {
    if (!seq) return;
    {
      std::lock_guard<std::mutex> hold(g_swaps_lock);
      if (seq > g_swap_done) g_swap_done = seq;
    }
    g_swaps_changed.notify_all();
  };
  for (;;) {
    Swap swap;
    bool superseded_evented = false;
    {
      std::unique_lock<std::mutex> hold(g_swaps_lock);
      while (g_swaps.empty()) {
        if (!settle) {
          g_swaps_changed.wait(hold);
        } else if (g_swaps_changed.wait_for(hold, std::chrono::milliseconds(100)) == std::cv_status::timeout) {
          settle = false;
          hold.unlock();
          if (!g_front_on_host.load() && g_host_refused_ms.load()) hide_host_layer();
          if (g_link_took_over.exchange(false) && !g_front_on_host.load()) hostlink::changed(true);
          hostlink::changed(g_front_on_host.load());
          hold.lock();
        }
      }
      swap = std::move(g_swaps.front());
      g_swaps.pop_front();
      if (swap.seq) g_swap_taken = swap.seq;
      superseded_evented =
          !g_front_on_host.load() &&
          last_present_ms != 0 &&
          (frames_now_ms() - last_present_ms) < kHiddenRetryIntervalMs &&
          !swap.blank && !is_eventless_swap(swap) &&
          !g_swaps.empty() && !g_swaps.front().blank && !is_eventless_swap(g_swaps.front()) &&
          swap_replaces_frame(g_swaps.front());
    }
    if (swap.blank) {
      if (g_shared_front) g_shared_front->store(0);
      last_present_ms = 0;
      g_display_hidden.store(false, std::memory_order_release);
      if (g_front_on_host.exchange(false)) gpu::present_surface(0);
      for (const SwapEvent& e : shown) gpu::event_signal(e.name, e.value);
      shown.clear();
      mark_done(swap.seq);
      continue;
    }
    if (superseded_evented) {
      if (!shown.empty()) {
        retire_front();
        for (const SwapEvent& e : shown) gpu::event_signal(e.name, e.value);
        shown.clear();
      }
      for (const SwapEvent& e : swap.waits)
        if (!gpu::event_wait(e.name, e.value, kSwapWaitMs)) wait_failed(swap.id, e);
      for (const SwapEvent& e : swap.signals) gpu::event_signal(e.name, e.value);
      if (swap.held) iosurface::unhold(swap.surface);
      swap.layers.clear();
      frame_info_tell(swap.id, 0, 0);
      mark_done(swap.seq);
      continue;
    }
    const bool trace_frames = log_on(Log::kFrames);
    const uint64_t taken_ms = trace_frames ? frames_now_ms() : 0;
    const bool composed = Composer::composes(swap);
    bool copied = false;
    bool hidden = false;
    const uint64_t period_ns = hostlink::g_refresh_hz > 0 ? 1000000000ull / hostlink::g_refresh_hz : 0;
    uint64_t asked_ns = 0, lead_ns = 0, not_before_ns = 0;
    if (g_frame_pace && !composed) asked_ns = frame_info_asked_glass(swap.requested, period_ns, &lead_ns);
    if (asked_ns + 2 * period_ns < swap.queued_ns || asked_ns > swap.queued_ns + 8 * period_ns + lead_ns) asked_ns = 0;
    uint32_t kept = 0;
    if (asked_ns) {
      std::lock_guard<std::mutex> hold(g_frame_info.lock);
      auto& pace = g_frame_info.pace;
      not_before_ns = pace.not_before(swap.id, asked_ns, swap.queued_ns, lead_ns, period_ns);
      kept = pace.later();
    }
    if (composed) {
      for (const SwapEvent& e : swap.waits)
        if (!gpu::event_wait(e.name, e.value, kSwapWaitMs)) wait_failed(swap.id, e);
      for (const SwapEvent& e : shown) gpu::event_signal(e.name, e.value);
      shown.clear();
      if (uint32_t composed_surface = g_composer.shown(swap)) present(swap.id, composed_surface);
      copied = true;
    } else {
      copied = present(swap.id, swap.surface, &swap, shown.empty() && g_front_on_host.load(), not_before_ns, &hidden,
                       g_display_hidden.load(std::memory_order_acquire));
    }
    last_present_ms = frames_now_ms();
    const bool display_hidden = hidden && !g_front_on_host.load();
    g_display_hidden.store(display_hidden, std::memory_order_release);
    if (asked_ns && copied) {
      const uint64_t replied_ns = frames_now_ns();
      uint64_t budget_ns;
      {
        std::lock_guard<std::mutex> hold(g_frame_info.lock);
        g_frame_info.pace.returned(swap.id, replied_ns);
        budget_ns = g_frame_info.pace.budget_ns();
      }
      if (trace_frames)
        logf("frame pace: swap %u asks for the refresh %lld us after it was given, its picture kept %u refreshes "
             "later; transit budget %llu us",
             swap.id, (long long)(asked_ns - swap.queued_ns) / 1000, kept,
             (unsigned long long)budget_ns / 1000);
    }
    if (swap.held) iosurface::unhold(swap.surface);
    swap.layers.clear();
    if (trace_frames) frames_note(taken_ms, swap.queued_ns / 1000000);
    for (const SwapEvent& e : shown) gpu::event_signal(e.name, e.value);
    shown = std::move(swap.signals);
    if (copied) {
      for (const SwapEvent& e : shown) gpu::event_signal(e.name, e.value);
      shown.clear();
    }
    mark_done(swap.seq);
    settle = true;
  }
  return nullptr;
}

void release_swaps(std::vector<Swap>& swaps) {
  for (Swap& s : swaps) {
    if (s.held) iosurface::unhold(s.surface);
  }
  swaps.clear();
}

void swaps_blank() {
  std::vector<Swap> dropped;
  {
    std::lock_guard<std::mutex> hold(g_swaps_lock);
    if (g_swaps_pid != getpid()) return;
    while (!g_swaps.empty() && is_eventless_swap(g_swaps.back())) {
      dropped.push_back(std::move(g_swaps.back()));
      g_swaps.pop_back();
    }
    g_display_hidden.store(false, std::memory_order_release);
    if (g_swaps.empty() || !g_swaps.back().blank) {
      Swap blank;
      blank.blank = true;
      g_swaps.push_back(std::move(blank));
    }
  }
  g_swaps_changed.notify_all();
  release_swaps(dropped);
}

uint64_t swap_event_name(uint32_t port) {
  uint64_t data = 0;
  if (!port) return 0;
  const Kobj kind = ipc::kobject_of(port, &data);
  if (kind == Kobj::kIoSurface) return iosurface::event_name(static_cast<uint32_t>(data));
  if (kind == Kobj::kIoConnect && (data & gpu::kEventPortTag)) return data & ~gpu::kEventPortTag;
  return 0;
}

void swap_end(Swap swap) {
  frame_info_asked(swap.id, swap.requested);
  std::unique_lock<std::mutex> hold(g_swaps_lock);
  if (g_swaps_pid != getpid()) {
    if (swap.waits.empty() && swap.signals.empty() && (!gpu::present() || gpu::kept_from_here())) {
      hold.unlock();
      if (uint32_t shown = g_composer.shown(swap)) present(swap.id, shown);
      return;
    }
    g_swaps.clear();
    g_display_hidden.store(false, std::memory_order_relaxed);
    g_swap_enqueued = 0;
    g_swap_taken = 0;
    g_swap_done = 0;
    pthread_t thread;
    if (create_host_thread(&thread, nullptr, show_swaps, nullptr) != 0) {
      logf("ikernel: no thread for the display's swaps (errno %d)", errno);
      hold.unlock();
      if (uint32_t shown = g_composer.shown(swap)) present(swap.id, shown);
      return;
    }
    pthread_detach(thread);
    g_swaps_pid = getpid();
  }
  bool presentable_surface = false;
  if (swap.surface) {
    const auto held_layer = std::find_if(swap.layers.begin(), swap.layers.end(),
                                         [&](const SwapLayer& l) { return l.surface == swap.surface && l.held; });
    if (held_layer != swap.layers.end()) {
      presentable_surface = held_layer->presentable;
    } else if (is_eventless_swap(swap)) {
      iosurface::Props lay;
      void* base = nullptr;
      swap.held = iosurface::hold(swap.surface, &lay, &base);
      presentable_surface = swap.held && valid_picture_layout(lay);
    } else {
      iosurface::Props lay;
      void* base = nullptr;
      if (iosurface::hold(swap.surface, &lay, &base)) {
        presentable_surface = valid_picture_layout(lay);
        iosurface::unhold(swap.surface);
      }
    }
  }
  swap.presentable = presentable_surface;
  swap.queued_ns = frames_now_ns();
  std::vector<Swap> dropped;
  if (is_eventless_swap(swap)) {
    const bool replaces_frame = swap_replaces_frame(swap);
    while (!g_swaps.empty() && is_eventless_swap(g_swaps.back()) &&
           (replaces_frame || (!g_swaps.back().surface && !Composer::composes(g_swaps.back())))) {
      dropped.push_back(std::move(g_swaps.back()));
      g_swaps.pop_back();
    }
  }
  const uint64_t seq = ++g_swap_enqueued;
  swap.seq = seq;
  const bool wait_hidden = !swap.blank && g_display_hidden.load(std::memory_order_acquire);
  const bool wait_shown = !swap.blank && !is_eventless_swap(swap) && g_front_on_host.load();
  g_swaps.push_back(std::move(swap));
  hold.unlock();
  g_swaps_changed.notify_all();
  release_swaps(dropped);
  if (wait_hidden) {
    hold.lock();
    g_swaps_changed.wait_for(hold, std::chrono::seconds(2), [&] {
      return g_swap_done >= seq || !g_display_hidden.load(std::memory_order_acquire);
    });
  } else if (wait_shown) {
    hold.lock();
    g_swaps_changed.wait_for(hold, std::chrono::milliseconds(kSwapWaitMs),
                             [&] { return swaps_pending(seq) <= kSwapsPending; });
  }
}

extern std::mutex g_hid_lock;
}

struct CursorImage {
  std::mutex lock;
  std::vector<uint8_t> pixels;
  uint32_t width = 0, height = 0;
  bool bgra = false;

  void update(const uint8_t* src, size_t stride, uint32_t w, uint32_t h, bool is_bgra) {
    const size_t row = size_t{w} * 4;
    const size_t bytes = row * h;
    std::lock_guard<std::mutex> hold(lock);
    if (w == width && h == height && is_bgra == bgra) {
      if (stride == row) {
        if (!memcmp(pixels.data(), src, bytes)) return;
      } else {
        uint32_t y = 0;
        while (y < h && !memcmp(pixels.data() + y * row, src + y * stride, row)) ++y;
        if (y == h) return;
      }
    }
    width = w;
    height = h;
    bgra = is_bgra;
    pixels.resize(bytes);
    for (uint32_t y = 0; y < h; ++y) memcpy(pixels.data() + y * row, src + y * stride, row);
    if (!bgra) {
      hostlink::cursor_image(w, h, pixels.data());
      return;
    }
    auto rgba = pixels;
    for (size_t i = 0; i < bytes; i += 4) std::swap(rgba[i], rgba[i + 2]);
    hostlink::cursor_image(w, h, rgba.data());
  }
};
CursorImage g_cursor_image;
std::mutex g_color_matrix_lock;
uint64_t g_color_matrix_gen = 0;

void update_cursor_layer(const std::string& inband, uint32_t sid, size_t delta) {
  const uint32_t panel_w = static_cast<uint32_t>(kPanelWidth);
  const uint32_t panel_h = static_cast<uint32_t>(kPanelHeight);
  int32_t dst[4] = {};
  if (inband.size() >= 0x11c + delta + sizeof dst)
    memcpy(dst, inband.data() + 0x11c + delta, sizeof dst);
  if (!sid || dst[2] <= 0 || dst[3] <= 0) {
    hostlink::cursor_pos(0, 0, 0, 0, panel_w, panel_h, false);
    return;
  }
  iosurface::Props lay{};
  void* base = nullptr;
  if (!iosurface::hold(sid, &lay, &base)) return;
  const uint32_t w = static_cast<uint32_t>(lay.width);
  const uint32_t h = static_cast<uint32_t>(lay.height);
  const size_t row = size_t{w} * 4;
  uint64_t tail = 0;
  if (base && w && h && lay.width <= 1024 && lay.height <= 1024 && lay.bytes_per_row >= row &&
      !__builtin_mul_overflow(uint64_t{h - 1}, lay.bytes_per_row, &tail) &&
      lay.offset <= lay.alloc_size && tail <= lay.alloc_size - lay.offset &&
      row <= lay.alloc_size - lay.offset - tail) {
    iosurface::cpu_reads(sid);
    const uint8_t* pixels = static_cast<const uint8_t*>(base) + lay.offset;
    g_cursor_image.update(pixels, lay.bytes_per_row, w, h, lay.pixel_format != 0x52474241u);
    hostlink::cursor_pos(dst[0], dst[1], static_cast<uint32_t>(dst[2]), static_cast<uint32_t>(dst[3]),
                         panel_w, panel_h, true);
  }
  iosurface::unhold(sid);
}

namespace { void reset_hid_after_fork(); }

void forget_credentials() {
  if (!identity::mac() && g_acm) {
    const int32_t pid = proc::self_pid();
    if (pid > 0) {
      shm::Hold hold(g_acm->lock);
      g_acm->contexts.release(pid);
    }
  }
  MacCredentials& mac = mac_credentials();
  if (!mac.lock.try_lock()) {
    new (&mac) MacCredentials();
    return;
  }
  mac.contexts.clear();
  mac.lock.unlock();
}

void reset_after_fork() {
  forget_credentials();
  g_iters.reset_after_fork();
  g_conns.reset_after_fork();
  new (&g_user_device_lock) std::mutex();
  for (std::mutex& m : g_package_locks) new (&m) std::mutex();
  for (uint64_t i = 0; Connection* c = g_conns.at(i); ++i) close_package(*c);
  new (&g_load_lock) Lock();
  if (!g_loaded.load(std::memory_order_relaxed)) {
    new (&g_nodes) std::vector<Node>();
    new (&g_default_serial) std::string();
    g_dt_root = g_battery = -1;
  }
  new (&g_frame_info) FrameInfo();
  new (&g_swaps_lock) std::mutex();
  new (&g_iter_lock) std::mutex();
  g_matching.clear();
  g_interest.clear();
  new (&g_swaps_changed) std::condition_variable();
  new (&g_swaps) std::deque<Swap>();
  g_swaps_pid = 0;
  new (&g_cursor_image) CursorImage();
  new (&g_color_matrix_lock) std::mutex();
  g_color_matrix_gen = 0;
  new (&g_composer) Composer();
  new (&g_front.lock) std::mutex();
  reset_hid_after_fork();
}

namespace {

constexpr uint32_t kHidEventServiceClientType = 0x65737563;
constexpr uint32_t kHidQueueBytes = 0x10000;
constexpr uint32_t kHidQueueSize = kHidQueueBytes - 12 - 28;
constexpr uint32_t kUsagePageConsumer = 0x0C, kUsagePageDigitizer = 0x0D;
constexpr uint32_t kUsagePointer = 0x02, kUsageConsumerControl = 0x01, kUsageTouchScreen = 0x04,
                   kUsageTouchPad = 0x05;
constexpr uint32_t kUsageStylus = 0x20;
constexpr uint32_t kUsagePageAppleVendor = 0xFF00, kUsagePageAppleVendorMotion = 0xFF0C, kUsagePageSensor = 0x20;
constexpr uint32_t kUsageAccel = 0x03, kUsageGyro = 0x09, kUsageCompass = 0x0A;
constexpr uint32_t kUsageCompassMotion = 0x04, kUsageDeviceMotion = 0x05,
                   kUsageCompassMotionAccessory = 0x08, kUsageDeviceOrientation = 0x8A;
constexpr uint32_t kUsageAmbientLight = 0x04;
constexpr uint32_t kUsagePageTelephony = 0x0B, kUsageTelephonyPhone = 0x01, kUsageRinger = 0x2E;

struct HidService {
  int node = -1;
  uint32_t usage_page = 0, usage = 0;
  uint32_t* queue = nullptr;
  uint32_t notify_port = 0;
  uint64_t owner = UINT64_MAX;
  uint64_t input_time = 0;
  uint32_t pointer_buttons = 0;
};
std::mutex g_hid_lock;
std::vector<HidService> g_hid;
bool g_ringer_on = true;
struct Finger { bool down, from_edge; int source; float x, y; };
Finger g_fingers[5], g_car_fingers[5];
struct { bool in_range, touching; int source; float x, y; } g_stylus;
struct {
  bool down[2];
  bool moved, two_finger, tap_drag, dragging, scrolling;
  int source;
  float start_x[2], start_y[2], last_x[2], last_y[2];
  uint32_t pending_finger;
  uint64_t sample_ns;
  bool pending;
  double scroll_x, scroll_y;
  uint64_t down_ns, last_tap_ns;
} g_trackpad{};
constexpr uint32_t kPointerButtonCount = 5;
constexpr uint32_t kPointerButtonMask = (1u << kPointerButtonCount) - 1;
struct PointerButtons { int source; uint32_t mask; };
std::vector<PointerButtons> g_pointer_buttons;

HidService* hid_service(int node) {
  for (auto& h : g_hid)
    if (h.node == node) return &h;
  HidService h;
  h.node = node;
  if (const Value* v = g_nodes[node].props.get("PrimaryUsagePage")) h.usage_page = static_cast<uint32_t>(v->num);
  if (const Value* v = g_nodes[node].props.get("PrimaryUsage")) h.usage = static_cast<uint32_t>(v->num);
  g_hid.push_back(h);
  return &g_hid.back();
}

HidService* hid_service_for(uint32_t page, uint32_t usage) {
  for (auto& h : g_hid)
    if (h.usage_page == page && h.usage == usage && g_nodes[h.node].keyboard < 0 &&
        !g_nodes[h.node].car_touch && !g_nodes[h.node].car_controls) return &h;
  return nullptr;
}

HidService* pointer_service() {
  for (const auto& m : g_mice)
    if (m.node >= 0 && published(g_nodes[m.node])) return hid_service(m.node);
  return hid_service_for(kUsagePageGenericDesktop, kUsagePointer);
}

uint64_t now_ns() {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<uint64_t>(ts.tv_sec) * 1000000000ull + static_cast<uint64_t>(ts.tv_nsec);
}

uint64_t mach_time_of(uint64_t& floor, uint64_t host_ns) {
  uint64_t at = commpage::absolute_time();
  if (host_ns) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t now_ns = static_cast<uint64_t>(ts.tv_sec) * 1000000000ull + static_cast<uint64_t>(ts.tv_nsec);
    constexpr uint64_t rate = commpage::kFrequency;
    if (host_ns <= now_ns && now_ns - host_ns < 250000000ull) at -= (now_ns - host_ns) * rate / 1000000000ull;
  }
  if (at < floor) at = floor;
  floor = at;
  return at;
}

void touches_note(uint64_t arrived, uint64_t stamped) {
  static uint64_t since = 0, moves = 0, last[2], close[2], longest[2];
  constexpr uint64_t rate = commpage::kFrequency;
  const uint64_t at[2] = {arrived, stamped};
  if (moves && arrived - last[0] > rate / 4) moves = 0;
  if (!moves) since = arrived, close[0] = close[1] = longest[0] = longest[1] = 0;
  for (int k = 0; k < 2; ++k) {
    const uint64_t gap = moves ? (at[k] - last[k]) * 1000000 / rate : 0;
    if (moves && gap < 1000) ++close[k];
    if (gap > longest[k]) longest[k] = gap;
    last[k] = at[k];
  }
  ++moves;
  if (arrived - since < rate) return;
  logf("touches: %llu moves in %llu ms; as they arrived %llu within 1 ms of the one before, longest gap %.1f ms; "
       "by their times %llu, %.1f ms",
       (unsigned long long)moves, (unsigned long long)((arrived - since) * 1000 / rate), (unsigned long long)close[0],
       longest[0] / 1000.0, (unsigned long long)close[1], longest[1] / 1000.0);
  moves = 0;
}

struct HidEventHeader {
  uint64_t timestamp, sender;
  uint32_t options, attribute_length, event_count;
} __attribute__((packed));

uint32_t hid_report_ios18(const void* data, uint32_t size, uint8_t* out, uint32_t room);

void hid_enqueue(HidService& d, const void* data, uint32_t size) {
  if (!d.queue || !d.notify_port) return;
  uint8_t older[2048];
  if (identity::older()) {
    size = hid_report_ios18(data, size, older, sizeof older);
    if (!size) return;
    data = older;
  }
  data_queue_put(d.queue, kHidQueueSize, d.notify_port, data, size);
}

struct HidDigitizerEventData {
  uint32_t size, type, options;
  uint8_t depth, reserved[3];
  double x, y, z;
  uint32_t transducer_index, transducer_type, identity, event_mask, child_event_mask, button_mask;
  double tip_pressure, barrel_pressure, twist;
  uint32_t orientation_type, pad;
  double quality, density, irregularity, major_radius, minor_radius, accuracy;
  uint32_t generation, will_update_mask, did_update_mask, pad2;
};
static_assert(sizeof(HidDigitizerEventData) == 160);

struct HidKeyboardEventData {
  uint32_t size, type, options;
  uint8_t depth, reserved[3];
  uint16_t usage_page, usage;
  uint32_t down, flags, press_count;
};
static_assert(sizeof(HidKeyboardEventData) == 32);

struct HidPointerEventData {
  uint32_t size, type, options;
  uint8_t depth, reserved[3];
  double x, y, z;
  uint32_t button_mask, pad;
};
static_assert(sizeof(HidPointerEventData) == 48);

struct HidDigitizerEventData18 {
  uint32_t size, type, options;
  uint8_t depth, reserved[3];
  int32_t x, y, z;
  uint32_t transducer_index, transducer_type, identity, event_mask, child_event_mask, button_mask;
  int32_t tip_pressure, barrel_pressure, twist;
  uint32_t orientation_type;
  int32_t quality, density, irregularity, major_radius, minor_radius, accuracy;
  uint32_t generation, will_update_mask, did_update_mask;
};
static_assert(sizeof(HidDigitizerEventData18) == 104);
static_assert(offsetof(HidDigitizerEventData18, transducer_index) == 0x1c);
static_assert(offsetof(HidDigitizerEventData18, orientation_type) == 0x40);

struct HidPointerEventData18 {
  uint32_t size, type, options;
  uint8_t depth, reserved[3];
  int32_t x, y, z;
  uint32_t button_mask;
};
static_assert(sizeof(HidPointerEventData18) == 32);

uint32_t hid_report_ios18(const void* data, uint32_t size, uint8_t* out, uint32_t room) {
  const auto* in = static_cast<const uint8_t*>(data);
  HidEventHeader h;
  if (size < sizeof h || room < sizeof h) return 0;
  memcpy(&h, in, sizeof h);
  memcpy(out, in, sizeof h);
  const auto fixed = [](double v) {
    return std::isfinite(v) ? static_cast<int32_t>(std::clamp(v * 65536.0, -2147483648.0, 2147483647.0)) : 0;
  };
  uint32_t from = 0, to = sizeof h;
  for (uint32_t k = 0; k < h.event_count; ++k) {
    from += sizeof h;
    uint32_t base[2];
    if (from + sizeof base > size) return 0;
    memcpy(base, in + from, sizeof base);
    if (base[0] < sizeof base || base[0] > size - from) return 0;
    union {
      HidDigitizerEventData18 digitizer;
      HidPointerEventData18 pointer;
    } e{};
    const void* event = in + from;
    uint32_t length = base[0];
    if (base[1] == 11 && length == sizeof(HidDigitizerEventData)) {
      HidDigitizerEventData d;
      memcpy(&d, event, sizeof d);
      e.digitizer = {sizeof e.digitizer, d.type, d.options, d.depth, {}, fixed(d.x), fixed(d.y), fixed(d.z),
                     d.transducer_index, d.transducer_type, d.identity, d.event_mask, d.child_event_mask,
                     d.button_mask, fixed(d.tip_pressure), fixed(d.barrel_pressure), fixed(d.twist),
                     d.orientation_type, fixed(d.quality), fixed(d.density), fixed(d.irregularity),
                     fixed(d.major_radius), fixed(d.minor_radius), fixed(d.accuracy), d.generation,
                     d.will_update_mask, d.did_update_mask};
      event = &e.digitizer;
      length = sizeof e.digitizer;
    } else if (base[1] == 17 && length == sizeof(HidPointerEventData)) {
      HidPointerEventData p;
      memcpy(&p, event, sizeof p);
      e.pointer = {sizeof e.pointer, p.type, p.options, p.depth, {}, fixed(p.x), fixed(p.y), fixed(p.z), p.button_mask};
      event = &e.pointer;
      length = sizeof e.pointer;
    }
    if (length > room - to) return 0;
    memcpy(out + to, event, length);
    to += length;
    from += base[0];
  }
  return to;
}

struct HidButtonEventData {
  uint32_t size, type, options;
  uint8_t depth, reserved[3];
  uint32_t mask, pressure;
  uint8_t number, clicks, pad[2];
  uint32_t state;
};
static_assert(sizeof(HidButtonEventData) == 32);

constexpr uint32_t kHidOptAbsolute = 1;

bool is_indirect_touchpad(int node) {
  if (node < 0 || static_cast<size_t>(node) >= g_nodes.size()) return false;
  const auto& props = g_nodes[node].props;
  const Value* page = props.get("PrimaryUsagePage");
  const Value* usage = props.get("PrimaryUsage");
  if (!page || !usage || page->num != kUsagePageDigitizer || usage->num != kUsageTouchPad) return false;
  const Value* integrated = props.get("DisplayIntegrated");
  return !integrated || !integrated->b;
}

void touch_from_host(HidService& d, uint32_t finger, uint32_t phase, float x, float y, uint64_t time_ns) {
  if (finger >= carplay::kMaxTouchSlots || phase > 4) return;
  const bool car = g_nodes[d.node].car_touch;
  const bool hover = phase == 4;
  if (hover && (car || finger != 0 || !identity::vision() || g_fingers[0].down)) return;
  const bool touchpad = !car && is_indirect_touchpad(d.node);
  auto* fingers = car ? g_car_fingers : g_fingers;
  auto sample = fingers[finger];
  auto& f = hover ? sample : fingers[finger];
  if (!hover && (phase == 0) == f.down) return;
  if (!car && !finger && phase == 0) home_cores::begin();
  if (!hover && !car && !finger && phase >= 2) home_cores::end();
  f.x = x < 0 ? 0 : x > 1 ? 1 : x;
  f.y = y < 0 ? 0 : y > 1 ? 1 : y;
  f.down = phase < 2;
  enum : uint32_t { kRange = 1, kTouch = 2, kPosition = 4, kCancel = 1u << 7, kFromEdgeTip = 1u << 11 };
  constexpr uint32_t kOptRange = 1u << 16, kOptTouch = 1u << 17, kOptDisplayIntegrated = 1u << 19;
  constexpr uint32_t kDigitizer = 11, kHand = 3, kFinger = 2;
  uint32_t change = hover ? (kRange | kPosition) : phase == 1 ? kPosition : (kRange | kTouch);
  const float kRimX = 2.0f / 25.4f * kPanelPpi / kPanelWidth, kRimY = 2.0f / 25.4f * kPanelPpi / kPanelHeight;
  if (phase == 0) f.from_edge = !car && !touchpad && (f.x < kRimX || f.x > 1 - kRimX || f.y < kRimY || f.y > 1 - kRimY);
  if (phase == 3) change |= kCancel;
  if (!hover && f.from_edge) change |= kFromEdgeTip;
  const bool mac = identity::mac();
  const bool collection = mac || touchpad;

  struct Element {
    HidEventHeader h;
    HidDigitizerEventData e;
  } __attribute__((packed));
  Element q[6] = {};
  HidEventHeader head{};
  const bool trace_move = phase == 1 && log_on(Log::kFrames);
  const uint64_t arrived = trace_move ? commpage::absolute_time() : 0;
  head.timestamp = mach_time_of(d.input_time, time_ns);
  if (trace_move) touches_note(arrived, head.timestamp);
  head.sender = car ? registry_id(object_data(d.node)) : g_nodes[d.node].id;
  HidDigitizerEventData hand{};
  hand.size = sizeof hand;
  hand.type = kDigitizer;
  constexpr uint32_t kOptCollection = 1u << 1;
  hand.transducer_type = kHand;
  hand.event_mask = change & ~kFromEdgeTip;
  unsigned active = 0;
  double sum_x = 0, sum_y = 0;
  uint32_t n = 1;
  for (uint32_t k = 0; k < 5; ++k) {
    bool changed = k == finger;
    auto& g = changed ? f : fingers[k];
    if (hover && !changed) continue;
    if (!g.down && !changed) continue;
    if (g.down) {
      ++active;
      if (collection) {
        sum_x += g.x;
        sum_y += g.y;
      }
    }
    HidDigitizerEventData e{};
    e.size = sizeof e;
    e.type = kDigitizer;
    e.options = kHidOptAbsolute | (hover ? kOptRange : g.down ? kOptRange | kOptTouch : 0);
    e.depth = 1;
    e.x = g.x;
    e.y = g.y;
    e.transducer_index = k + 1;
    e.transducer_type = kFinger;
    e.identity = k + 2;
    e.event_mask = changed ? change : 0;
    e.orientation_type = 2;
    e.quality = e.density = e.irregularity = 1.0;
    e.major_radius = e.minor_radius = 5.0;
    hand.child_event_mask |= e.event_mask;
    q[n].h = head;
    q[n].h.options = e.options;
    q[n++].e = e;
  }
  head.options = kHidOptAbsolute | (hover ? kOptRange : active ? kOptRange | kOptTouch : 0);
  hand.options = head.options | (touchpad ? kOptCollection : (kOptDisplayIntegrated | (mac ? kOptCollection : 0)));
  hand.x = collection && active ? sum_x / active : f.x;
  hand.y = collection && active ? sum_y / active : f.y;
  q[0].h = head;
  q[0].e = hand;
  for (uint32_t k = 0; k < n; ++k) q[k].h.event_count = n;
  hid_enqueue(d, q, n * static_cast<uint32_t>(sizeof(Element)));
}

struct HidGenericGestureEventData {
  uint32_t size, type, options;
  uint8_t depth, reserved[3];
  uint32_t gesture_type, tap_count;
} __attribute__((packed));

void pencil_tap_from_host(HidService& d, uint64_t time_ns) {
  struct {
    HidEventHeader h;
    HidGenericGestureEventData e;
  } __attribute__((packed)) q{};
  q.h.timestamp = mach_time_of(d.input_time, time_ns);
  q.h.sender = g_nodes[d.node].id;
  q.h.event_count = 1;
  q.e.size = sizeof q.e;
  q.e.type = 39;
  q.e.options = (1u | 4u) << 24;
  q.e.gesture_type = 0;
  q.e.tap_count = 2;
  hid_enqueue(d, &q, sizeof q);
}

void stylus_from_host(HidService& d, uint32_t phase, uint32_t flags, float x, float y,
                      float pressure, float altitude, float azimuth, uint64_t time_ns) {
  const float cx = x < 0.f ? 0.f : x > 1.f ? 1.f : x;
  const float cy = y < 0.f ? 0.f : y > 1.f ? 1.f : y;
  const bool in_range = (flags & 1u) != 0 && phase != 2 && phase != 6;
  const bool touch = in_range && ((flags & 2u) != 0) && phase != 0 && phase != 1 && phase != 5;
  const bool eraser = (flags & 4u) != 0;
  const bool barrel = (flags & 8u) != 0;

  enum : uint32_t {
    kRange = 1u,
    kTouch = 2u,
    kPosition = 4u,
    kAttribute = 1u << 6,
    kCancel = 1u << 7,
  };
  constexpr uint32_t kOptRange = 1u << 16, kOptTouch = 1u << 17, kOptInvert = 1u << 18,
                     kOptDisplayIntegrated = 1u << 19;
  constexpr uint32_t kDigitizer = 11, kStylus = 0;

  uint32_t change = 0;
  if (in_range != g_stylus.in_range) change |= kRange;
  if (touch != g_stylus.touching) change |= kTouch;
  if (phase == 1 || phase == 4 || (in_range && (cx != g_stylus.x || cy != g_stylus.y)))
    change |= kPosition | kAttribute;
  if (phase == 6) change |= kCancel;
  if (!change) change = kPosition | kAttribute;

  g_stylus.in_range = in_range;
  g_stylus.touching = touch;
  g_stylus.x = cx;
  g_stylus.y = cy;

  struct Element {
    HidEventHeader h;
    HidDigitizerEventData e;
  } __attribute__((packed));
  Element q[2] = {};

  HidEventHeader head{};
  head.timestamp = mach_time_of(d.input_time, time_ns);
  head.sender = g_nodes[d.node].id;
  head.options = kHidOptAbsolute | (in_range ? kOptRange : 0) | (touch ? kOptTouch : 0);
  head.event_count = 2;

  HidDigitizerEventData parent{};
  parent.size = sizeof parent;
  parent.type = kDigitizer;
  parent.options = head.options | kOptDisplayIntegrated;
  parent.x = cx;
  parent.y = cy;
  parent.transducer_type = kStylus;
  parent.event_mask = change;
  parent.child_event_mask = change;

  HidDigitizerEventData tip{};
  tip.size = sizeof tip;
  tip.type = kDigitizer;
  tip.options = head.options | (eraser ? kOptInvert : 0);
  tip.depth = 1;
  tip.x = cx;
  tip.y = cy;
  tip.transducer_index = 1;
  tip.transducer_type = kStylus;
  tip.identity = 1;
  tip.event_mask = change;
  tip.button_mask = (touch ? 1u : 0u) | (barrel ? 2u : 0u);
  constexpr double kMaxPencilPressure = 500.0;
  constexpr double kNominalPencilPressure = 120.0;
  constexpr double kHalfPi = 1.5707963267948966;
  constexpr double kTwoPi = 6.2831853071795865;
  tip.tip_pressure =
      touch ? (pressure > 0.f ? (pressure > 1.f ? kMaxPencilPressure
                                                : static_cast<double>(pressure) * kMaxPencilPressure)
                              : kNominalPencilPressure)
            : 0.0;
  tip.barrel_pressure = barrel ? 1.0 : 0.0;
  tip.orientation_type = 1;
  tip.quality = altitude < 0.f ? 0.0 : altitude > kHalfPi ? kHalfPi : static_cast<double>(altitude);
  tip.density = azimuth < 0.f ? 0.0 : azimuth >= kTwoPi ? 0.0 : static_cast<double>(azimuth);
  tip.irregularity = 1.0;
  tip.major_radius = tip.minor_radius = 0.5;

  q[0].h = head;
  q[0].e = parent;
  q[1].h = head;
  q[1].h.options = tip.options;
  q[1].e = tip;
  hid_enqueue(d, q, sizeof q);
}

void enqueue_key(HidService& d, uint32_t usage_page, uint32_t usage, bool down, uint64_t timestamp = 0) {
  struct {
    HidEventHeader h;
    HidKeyboardEventData e;
  } __attribute__((packed)) q{};
  q.h.timestamp = timestamp ? timestamp : mach_time_of(d.input_time, 0);
  q.h.sender = registry_id(object_data(d.node));
  q.h.options = kHidOptAbsolute;
  q.h.event_count = 1;
  q.e.size = sizeof q.e;
  q.e.type = 3;
  q.e.options = kHidOptAbsolute;
  q.e.usage_page = static_cast<uint16_t>(usage_page);
  q.e.usage = static_cast<uint16_t>(usage);
  q.e.down = down;
  q.e.press_count = 1;
  hid_enqueue(d, &q, sizeof q);
}

void release_keyboard(unsigned slot) {
  auto& k = g_keyboards[slot];
  HidService& d = *hid_service(k.node);
  for (auto it = k.held.rbegin(); it != k.held.rend(); ++it)
    enqueue_key(d, *it >> 16, *it & 0xffff, false);
  k.held.clear();
  k.leds = 0;
  enqueue_key(d, kUsagePageKeyboard, kUsageKeyboardPower, false);
}

bool valid_key(uint32_t key) {
  uint32_t page = key >> 16, usage = key & 0xffff;
  return (page == kUsagePageKeyboard && usage >= 4 && usage <= 0xe7 && usage != kUsageKeyboardPower) ||
         (page == kUsagePageConsumer && usage && usage <= 0x2ff) || (page == 0xff && usage == 3);
}

void keyboard_key(const hostlink::Input& in) {
  auto& k = g_keyboards[in.slot];
  uint32_t page = in.a >> 16, usage = in.a & 0xffff;
  auto it = std::find(k.held.begin(), k.held.end(), in.a);
  if (in.b) {
    if (it != k.held.end()) return;
    k.held.push_back(in.a);
  } else {
    if (it == k.held.end()) return;
    k.held.erase(it);
  }
  HidService& d = *hid_service(k.node);
  enqueue_key(d, page, usage, in.b, mach_time_of(d.input_time, in.time_ns));
}

struct HidGameControllerEventData {
  uint32_t size, type, options;
  uint8_t depth, reserved[3];
  uint32_t controller_type;
  int32_t dpad_up, dpad_down, dpad_left, dpad_right;
  int32_t face_x, face_y, face_a, face_b;
  int32_t stick_x, stick_y, stick_z, stick_rz;
  int32_t l1, l2, r1, r2;
  uint32_t stick_buttons;
  int32_t l4, r4, m1, m2, m3, m4;
};
static_assert(sizeof(HidGameControllerEventData) == 112);

struct GamepadKey {
  uint32_t bit, usage;
};
constexpr GamepadKey kGamepadKeys[] = {{16, 0x204}, {17, 0x209}, {18, 0x223}, {19, 0xb2}};

struct PadVendorEvent {
  HidEventHeader h;
  uint32_t size, type, options;
  uint8_t depth, reserved[3];
  uint16_t page, usage;
  uint32_t version, length;
} __attribute__((packed));

struct PadReport {
  HidEventHeader h;
  HidGameControllerEventData e;
  PadVendorEvent child;
  uint64_t valid;
  float fields[49];
} __attribute__((packed));

void enqueue_gamepad(HidService& d, const GamepadSlot& pad, uint32_t buttons, const float* axes, uint64_t timestamp) {
  PadReport q{};
  q.h.timestamp = timestamp;
  q.h.sender = registry_id(object_data(d.node));
  q.h.options = kHidOptAbsolute;
  q.h.event_count = 1;
  q.e.size = sizeof q.e;
  q.e.type = 35;
  q.e.options = kHidOptAbsolute;
  q.e.controller_type = 1;
  auto fixed = [](float v, float lo) { return static_cast<int32_t>(lrintf((v < lo ? lo : v > 1 ? 1 : v) * 65536)); };
  auto bit = [&](uint32_t b) { return static_cast<int32_t>(buttons >> b & 1) << 16; };
  q.e.face_a = bit(0);
  q.e.face_b = bit(1);
  q.e.face_x = bit(2);
  q.e.face_y = bit(3);
  q.e.l1 = bit(4);
  q.e.r1 = bit(5);
  q.e.stick_buttons = (buttons >> 8 & 1) | (buttons >> 9 & 1) << 1;
  q.e.dpad_up = bit(12);
  q.e.dpad_down = bit(13);
  q.e.dpad_left = bit(14);
  q.e.dpad_right = bit(15);
  q.e.stick_x = fixed(axes[0], -1);
  q.e.stick_y = fixed(axes[1], -1);
  q.e.stick_z = fixed(axes[2], -1);
  q.e.stick_rz = fixed(axes[3], -1);
  q.e.l2 = fixed(axes[4], 0);
  q.e.r2 = fixed(axes[5], 0);
  q.e.m1 = bit(20);
  q.e.m2 = bit(21);
  q.e.m3 = bit(22);
  q.e.m4 = bit(23);
  const auto& info = g_inputs->gamepads[g_nodes[d.node].gamepad];
  bool surface = info.flags & kPadSurface;
  bool paddles = info.flags & kPadPaddles;
  if (!surface && !paddles) return hid_enqueue(d, &q, offsetof(PadReport, child));
  q.h.event_count = 2;
  q.child.h = q.h;
  q.child.h.event_count = 1;
  q.child.size = sizeof q - offsetof(PadReport, child.size);
  q.child.type = 1;
  q.child.depth = 1;
  q.child.page = kUsagePageAppleVendor;
  q.child.usage = 0x43;
  q.child.length = sizeof q.valid + sizeof q.fields;
  auto field = [&](unsigned i, float v) {
    q.fields[i] = std::clamp(v, 0.f, 1.f);
    q.valid |= 1ull << i;
  };
  auto directions = [&](unsigned i, float x, float y) {
    field(i, y);
    field(i + 1, -y);
    field(i + 2, -x);
    field(i + 3, x);
  };
  for (unsigned i = 0; i < 4; ++i) field(i, buttons >> (12 + i) & 1);
  for (unsigned i = 0; i < 6; ++i) field(4 + i, buttons >> i & 1);
  directions(10, axes[0], axes[1]);
  directions(14, axes[2], axes[3]);
  field(18, axes[4]);
  field(19, axes[5]);
  field(20, buttons >> 8 & 1);
  field(21, buttons >> 9 & 1);
  if (surface) {
    directions(25, pad.touch[0], pad.touch[1]);
    directions(29, pad.touch[2], pad.touch[3]);
    field(33, pad.contacts >> 2 & 1);
  }
  if (paddles) {
    for (unsigned i = 0; i < 4; ++i) {
      field(43 + i, buttons >> (20 + i) & 1);
      if (info.vendor == 0x045e) field(25 + i, buttons >> (20 + i) & 1);
    }
  }
  hid_enqueue(d, &q, sizeof q);
}

void gamepad_report(GamepadSlot& pad, uint32_t buttons, const float* axes, uint64_t time_ns,
                    bool opening = false, bool touch_changed = false) {
  constexpr float neutral[6] = {};
  HidService& d = *hid_service(pad.node);
  uint64_t timestamp = mach_time_of(d.input_time, time_ns);
  uint32_t changed = buttons ^ (opening ? 0 : pad.buttons);
  if ((changed & 0xf0ffff) || touch_changed || (opening && pad.contacts) ||
      memcmp(axes, opening ? neutral : pad.axes, sizeof pad.axes)) {
    enqueue_gamepad(d, pad, buttons, axes, timestamp);
    if (!opening && axes != pad.axes) memcpy(pad.axes, axes, sizeof pad.axes);
  }
  for (const auto& k : kGamepadKeys) {
    if (!(changed >> k.bit & 1)) continue;
    bool down = buttons >> k.bit & 1;
    ILOG(kMissing, "gamepad consumer %#x %s at %llu", k.usage, down ? "down" : "up", (unsigned long long)timestamp);
    enqueue_key(d, kUsagePageConsumer, k.usage, down, timestamp);
  }
  pad.buttons = buttons;
}

struct HidScrollEventData {
  uint32_t size, type, options;
  uint8_t depth, reserved[3];
  int32_t x, y, z;
};
static_assert(sizeof(HidScrollEventData) == 28);

void scroll_event(HidService& d, float x, float y, uint64_t timestamp, float z = 0.0f) {
  if (!(fabsf(x) < 32768 && fabsf(y) < 32768 && fabsf(z) < 32768)) return;
  struct {
    HidEventHeader h;
    HidScrollEventData e;
  } __attribute__((packed)) q{};
  q.h.timestamp = timestamp;
  q.h.sender = registry_id(object_data(d.node));
  q.h.event_count = 1;
  q.e.size = sizeof q.e;
  q.e.type = 6;
  q.e.x = static_cast<int32_t>(roundf(x * 65536.f));
  q.e.y = static_cast<int32_t>(roundf(y * 65536.f));
  q.e.z = static_cast<int32_t>(roundf(z * 65536.f));
  hid_enqueue(d, &q, sizeof q);
}

struct HidMotionEventData {
  uint32_t size, type, options;
  uint8_t depth, reserved[3];
  int32_t x, y, z;
  uint32_t motion_type, motion_subtype, sequence;
};
static_assert(sizeof(HidMotionEventData) == 40);

void pad_sensor(GamepadSlot& pad, const hostlink::Input& in) {
  auto& d = *hid_service(pad.node);
  struct {
    PadVendorEvent parent;
    HidEventHeader h;
    HidMotionEventData e;
  } __attribute__((packed)) q{};
  q.parent.h = {mach_time_of(d.input_time, in.time_ns), registry_id(object_data(d.node)), 0, 0, 2};
  q.parent.size = sizeof(PadVendorEvent) - sizeof(HidEventHeader);
  q.parent.type = 1;
  q.parent.page = kUsagePageAppleVendor;
  q.parent.usage = 0x3b;
  q.h = q.parent.h;
  q.h.event_count = 1;
  q.e.size = sizeof q.e;
  q.e.type = in.a == hostlink::kAccelerometer ? 13 : 20;
  q.e.depth = 1;
  auto fixed = [](float v) { return static_cast<int32_t>(std::clamp(v, -32768.f, 32767.f) * 65536); };
  q.e.x = fixed(in.motion[0]);
  q.e.y = fixed(in.motion[1]);
  q.e.z = fixed(in.motion[2]);
  q.e.sequence = ++pad.sequence;
  hid_enqueue(d, &q, sizeof q);
}

void motion_from_host(HidService& d, uint32_t type, double x, double y, double z, uint64_t time_ns) {
  static uint32_t sequence;
  struct {
    HidEventHeader h;
    HidMotionEventData e;
  } __attribute__((packed)) q{};
  q.h.timestamp = mach_time_of(d.input_time, time_ns);
  q.h.sender = g_nodes[d.node].id;
  q.h.event_count = 1;
  q.e.size = sizeof q.e;
  q.e.type = type;
  auto fixed = [](double v) { return static_cast<int32_t>(v * 65536.0); };
  q.e.x = fixed(x);
  q.e.y = fixed(y);
  q.e.z = fixed(z);
  q.e.sequence = ++sequence;
  hid_enqueue(d, &q, sizeof q);
}

struct HidOrientationEventData {
  uint32_t size, type, options;
  uint8_t depth, reserved[3];
  uint32_t usage, unused[3];
  uint32_t orientation_type;
};
static_assert(sizeof(HidOrientationEventData) == 36);

void orientation_from_host(HidService& d, uint32_t orientation, uint64_t time_ns) {
  if (orientation < 1 || orientation > 6) return;
  struct {
    HidEventHeader h;
    HidOrientationEventData e;
    HidEventHeader child_h;
    uint32_t size, type, options;
    uint8_t depth, reserved[3];
    uint16_t usage_page, usage;
    uint32_t version, length;
    uint64_t time;
  } __attribute__((packed)) q{};
  q.h.timestamp = mach_time_of(d.input_time, time_ns);
  q.h.sender = g_nodes[d.node].id;
  q.h.event_count = 2;
  q.e.size = sizeof q.e;
  q.e.type = 10;
  q.e.usage = 100 + orientation;
  q.e.orientation_type = 1;
  q.child_h = q.h;
  q.child_h.event_count = 1;
  q.size = sizeof q - offsetof(decltype(q), size);
  q.type = 1;
  q.depth = 1;
  q.usage_page = 0xFF15;
  q.usage = 2;
  q.length = sizeof q.time;
  q.time = q.h.timestamp;
  hid_enqueue(d, &q, sizeof q);
}

struct DeviceMotionReport {
  uint8_t version, status_low, status_high, reserved[9];
  float attitude[4];
  float rotation_rate[3], user_acceleration[3];
  uint8_t trailer[8];
};
static_assert(sizeof(DeviceMotionReport) == 60);

struct HidDeviceMotionEvent {
  HidEventHeader h;
  uint32_t size, type, options;
  uint8_t depth, reserved[3];
  uint16_t usage_page, usage;
  uint32_t version, length;
  DeviceMotionReport report;
} __attribute__((packed));
static_assert(sizeof(HidDeviceMotionEvent) == 116);

struct CompassMotionReport {
  uint8_t version;
  int8_t calibration_level;
  uint16_t status;
  uint64_t source_id;
  float cal_score;
  float mag_raw[3];
  float attitude[4];
  float rotation_rate[3];
  float user_acceleration[3];
  float heading_deg;
  float heading_accuracy_deg;
  float mag_bias[3];
  float mag_bias_var[3];
  float mount_angle_deg;
  uint32_t trailer;
} __attribute__((packed));
static_assert(sizeof(CompassMotionReport) == 108);
static_assert(offsetof(CompassMotionReport, version) == 0x00);
static_assert(offsetof(CompassMotionReport, calibration_level) == 0x01);
static_assert(offsetof(CompassMotionReport, status) == 0x02);
static_assert(offsetof(CompassMotionReport, source_id) == 0x04);
static_assert(offsetof(CompassMotionReport, cal_score) == 0x0C);
static_assert(offsetof(CompassMotionReport, mag_raw) == 0x10);
static_assert(offsetof(CompassMotionReport, attitude) == 0x1C);
static_assert(offsetof(CompassMotionReport, rotation_rate) == 0x2C);
static_assert(offsetof(CompassMotionReport, user_acceleration) == 0x38);
static_assert(offsetof(CompassMotionReport, heading_deg) == 0x44);
static_assert(offsetof(CompassMotionReport, heading_accuracy_deg) == 0x48);
static_assert(offsetof(CompassMotionReport, mag_bias) == 0x4C);
static_assert(offsetof(CompassMotionReport, mag_bias_var) == 0x58);
static_assert(offsetof(CompassMotionReport, mount_angle_deg) == 0x64);
static_assert(offsetof(CompassMotionReport, trailer) == 0x68);

struct HidCompassMotionEvent {
  HidEventHeader h;
  uint32_t size, type, options;
  uint8_t depth, reserved[3];
  uint16_t usage_page, usage;
  uint32_t version, length;
  CompassMotionReport report;
} __attribute__((packed));
static_assert(sizeof(HidCompassMotionEvent) == 164);

struct LatestMotion {
  shm::Lock lock;
  uint64_t time_ns;
  HidDeviceMotionEvent event;
};
struct LatestCompassMotion {
  shm::Lock lock;
  uint64_t time_ns;
  uint32_t rate_us[2];
  bool rate_configured[2];
  HidCompassMotionEvent event;
};
LatestMotion* g_latest_motion;
LatestCompassMotion* g_latest_compass_motion;

void device_motion_from_host(int node, const float* m, uint64_t time_ns) {
  static uint64_t floor;
  HidDeviceMotionEvent e{};
  e.h = {mach_time_of(floor, time_ns), g_nodes[node].id, 1, 0, 1};
  e.size = sizeof e - sizeof e.h;
  e.type = 1;
  e.options = 1;
  e.usage_page = kUsagePageAppleVendorMotion;
  e.usage = kUsageDeviceMotion;
  e.length = sizeof e.report;
  e.report.version = 3;
  e.report.status_high = 1;
  memcpy(e.report.attitude, m, 16);
  memcpy(e.report.rotation_rate, m + 4, 12);
  memcpy(e.report.user_acceleration, m + 7, 12);
  if (g_latest_motion) {
    const uint64_t recv_ns = now_ns();
    shm::Hold hold(g_latest_motion->lock);
    g_latest_motion->time_ns = (time_ns > 0 && time_ns <= recv_ns) ? time_ns : recv_ns;
    g_latest_motion->event = e;
  }
  for (auto& h : g_hid)
    if (h.node == node) hid_enqueue(h, &e, sizeof e);
}

struct HidAmbientLightEventData {
  uint32_t size, type, options;
  uint8_t depth, reserved[3];
  uint32_t level;
  uint32_t channel[4];
  uint8_t brightness_changed, color_space, pad[2];
  double color[3], illuminance, color_temperature;
};
static_assert(sizeof(HidAmbientLightEventData) == 80);

void ambient_light_from_host(HidService& d, double x, double y, double z, uint64_t time_ns) {
  struct {
    HidEventHeader h;
    HidAmbientLightEventData e;
  } __attribute__((packed)) q{};
  q.h.timestamp = mach_time_of(d.input_time, time_ns);
  q.h.sender = g_nodes[d.node].id;
  q.h.options = kHidOptAbsolute;
  q.h.event_count = 1;
  q.e.size = sizeof q.e;
  q.e.type = 12;
  q.e.options = kHidOptAbsolute;
  q.e.level = !(y > 0) ? 0 : y > 1e6 ? 1000000u : static_cast<uint32_t>(y);
  q.e.color_space = 1;
  q.e.color[0] = x;
  q.e.color[1] = y;
  q.e.color[2] = z;
  q.e.illuminance = y;
  const double sum = x + y + z;
  if (std::isfinite(sum) && sum > 0) {
    const double denom = 0.1858 - y / sum;
    if (std::fabs(denom) > 1e-6) {
      const double n = (x / sum - 0.3320) / denom;
      const double cct = ((449 * n + 3525) * n + 6823.3) * n + 5520.33;
      if (std::isfinite(cct) && cct > 0) q.e.color_temperature = cct;
    }
  }
  hid_enqueue(d, &q, sizeof q);
}

void compass_motion_from_host(int node_04, int node_08, const float* m, uint32_t cal_flags, uint64_t time_ns) {
  static uint64_t floor;
  const int primary_node = node_08 >= 0 ? node_08 : node_04;
  if (primary_node < 0) return;
  HidCompassMotionEvent e{};
  e.h = {mach_time_of(floor, time_ns), g_nodes[primary_node].id, 1, 0, 1};
  e.size = sizeof e - sizeof e.h;
  e.type = 1;
  e.options = 1;
  e.usage_page = kUsagePageAppleVendorMotion;
  e.usage = primary_node == node_08 ? kUsageCompassMotionAccessory : kUsageCompassMotion;
  e.length = sizeof e.report;
  e.report.version = 2;
  const uint32_t raw_level = cal_flags & 0xFFu;
  const bool has_gyro = (cal_flags & 0x100u) != 0;
  const uint8_t level = static_cast<uint8_t>(raw_level > 5 ? 5 : raw_level);
  e.report.calibration_level = static_cast<int8_t>(level);
  uint16_t status = 0x011Cu;
  if (has_gyro) status |= 0x0200u;
  if (level > 0) status |= 0x2400u;
  e.report.status = status;
  e.report.source_id = 0;
  e.report.cal_score = level > 0 ? static_cast<float>(level) / 5.0f : -1.0f;
  memcpy(e.report.mag_raw, m + 10, 12);
  memcpy(e.report.attitude, m, 16);
  memcpy(e.report.rotation_rate, m + 4, 12);
  memcpy(e.report.user_acceleration, m + 7, 12);
  e.report.heading_deg = m[16];
  e.report.heading_accuracy_deg = m[17];
  memcpy(e.report.mag_bias, m + 13, 12);
  e.report.mag_bias_var[0] = 1.0f;
  e.report.mag_bias_var[1] = 1.0f;
  e.report.mag_bias_var[2] = 1.0f;
  e.report.mount_angle_deg = -1.0f;
  e.report.trailer = 0;
  if (g_latest_compass_motion) {
    const uint64_t recv_ns = now_ns();
    shm::Hold hold(g_latest_compass_motion->lock);
    g_latest_compass_motion->time_ns = (time_ns > 0 && time_ns <= recv_ns) ? time_ns : recv_ns;
    g_latest_compass_motion->event = e;
  }
  auto enqueue_for = [&](int node, uint16_t usage) {
    if (node < 0) return;
    e.h.sender = g_nodes[node].id;
    e.usage = usage;
    for (auto& h : g_hid)
      if (h.node == node) hid_enqueue(h, &e, sizeof e);
  };
  enqueue_for(node_04, kUsageCompassMotion);
  enqueue_for(node_08, kUsageCompassMotionAccessory);
}

struct MotionSensor {
  hostlink::Sensor sensor;
  uint32_t page, usage, event_type;
};
constexpr MotionSensor kMotionSensors[] = {
    {hostlink::kAccelerometer, kUsagePageAppleVendor, kUsageAccel, 13},
    {hostlink::kGyro, kUsagePageAppleVendor, kUsageGyro, 20},
    {hostlink::kMagnetometer, kUsagePageAppleVendor, kUsageCompass, 21},
    {hostlink::kDeviceMotion, kUsagePageAppleVendorMotion, kUsageDeviceMotion, 1},
    {hostlink::kOrientation, kUsagePageSensor, kUsageDeviceOrientation, 10},
    {hostlink::kAmbientLight, kUsagePageAppleVendor, kUsageAmbientLight, 12},
    {hostlink::kCompassMotion, kUsagePageAppleVendorMotion, kUsageCompassMotion, 1},
    {hostlink::kCompassMotion, kUsagePageAppleVendorMotion, kUsageCompassMotionAccessory, 1}};

const MotionSensor* motion_sensor_of(uint32_t page, uint32_t usage) {
  for (const auto& m : kMotionSensors)
    if (m.page == page && m.usage == usage) return &m;
  return nullptr;
}

int hid_node_of(uint32_t page, uint32_t usage) {
  for (size_t n = 0; n < g_nodes.size(); ++n) {
    const Value* p = g_nodes[n].props.get("PrimaryUsagePage");
    const Value* u = g_nodes[n].props.get("PrimaryUsage");
    if (p && u && p->num == page && u->num == usage && conforms(g_nodes[n], "IOHIDEventService"))
      return static_cast<int>(n);
  }
  return -1;
}

const MotionSensor* motion_sensor_of(int node) {
  const Value* page = g_nodes[node].props.get("PrimaryUsagePage");
  const Value* usage = g_nodes[node].props.get("PrimaryUsage");
  if (!page || !usage) return nullptr;
  return motion_sensor_of(static_cast<uint32_t>(page->num), static_cast<uint32_t>(usage->num));
}

bool decode_hid_fixed(const Value& val, int64_t* out) {
  if (val.t == Value::kNumber) {
    if (val.is_float()) {
      const double d = val.real();
      if (!std::isfinite(d)) return false;
      const double clamped = d < -1024.0 ? -1024.0 : d > 1024.0 ? 1024.0 : d;
      *out = static_cast<int64_t>(std::llround(clamped * 65536.0));
      return true;
    }
    *out = val.bits == 32 ? static_cast<int64_t>(static_cast<int32_t>(val.num))
                          : static_cast<int64_t>(val.num);
    return true;
  }
  if (val.t == Value::kData) {
    if (val.s.size() == 4) {
      int32_t v32 = 0;
      memcpy(&v32, val.s.data(), 4);
      *out = v32;
      return true;
    }
    if (val.s.size() == 8) {
      int64_t v64 = 0;
      memcpy(&v64, val.s.data(), 8);
      *out = v64;
      return true;
    }
  }
  return false;
}

bool apply_hid_params(const Value& v) {
  if (!g_inputs || v.t != Value::kDict) return false;
  bool updated = false;
  auto apply_dict = [&](const Value& dict) {
    for (size_t i = 0; i < HidParams::kCount; ++i) {
      const Value* val = dict.get(kHidAccelKeys[i]);
      int64_t fixed = 0;
      if (!val || !decode_hid_fixed(*val, &fixed)) continue;
      shm::Hold hold(g_inputs->lock);
      g_inputs->hid_params.values[i] = fixed;
      g_inputs->hid_params.set[i] = true;
      updated = true;
    }
  };
  apply_dict(v);
  if (const Value* nested = v.get("HIDParameters"); nested && nested->t == Value::kDict)
    apply_dict(*nested);
  return updated;
}

void service_properties(int node, uint32_t generation, const Request& rq) {
  if (!(rq.bits & 0x80000000u ) || rq.size < 24 + 4 + 16) return;
  uint32_t count = 0;
  memcpy(&count, rq.body, 4);
  if (!count || rq.body[4 + 11] != 1 ) return;
  uint64_t addr;
  uint32_t size;
  memcpy(&addr, rq.body + 4, 8);
  memcpy(&size, rq.body + 4 + 12, 4);
  if (!size || size > (1u << 20) || !vm::range_in_guest(addr, size)) return;
  std::string raw(size, '\0');
  Value v;
  if (!trap::copy_in(raw.data(), addr, size) || !parse_matching(raw, &v, true))
    return;
  if (conforms(g_nodes[node], "IOHIDSystem")) {
    (void)apply_hid_params(v);
    return;
  }
  if (int slot = g_nodes[node].gamepad; slot >= 0) {
    std::lock_guard<std::mutex> hold(g_hid_lock);
    if (!current_input(g_nodes[node], generation)) return;
    if (const Value* motor = v.get("iDroidGamepadMotor"); motor && motor->t == Value::kNumber) {
      hostlink::gamepad_motor(slot, motor->num);
      return;
    }
    if (const Value* rgb = v.get("iDroidGamepadColor"); rgb && rgb->t == Value::kNumber) {
      shm::Hold guard(g_inputs->lock);
      if (g_inputs->gamepads[slot].flags & kPadRGB) {
        auto& color = g_inputs->settings[slot].color;
        color = rgb->num & 0xffffff;
        hostlink::gamepad_color(slot, color);
      }
      return;
    }
    if (const Value* motion = v.get("iDroidGamepadMotion"); motion && motion->t == Value::kNumber) {
      shm::Hold guard(g_inputs->lock);
      if (g_inputs->gamepads[slot].flags & (kPadAccel | kPadGyro)) {
        g_inputs->settings[slot].motion = motion->num != 0;
        hostlink::gamepad_motion(slot, motion->num != 0);
      }
      return;
    }
    if (const Value* lights = v.get("JoyConPlayerLights")) {
      if (const Value* leds = lights->get("LED"); leds && leds->arr.size() == 4) {
        unsigned player = 0;
        for (const auto& led : leds->arr) {
          if (led.s == "OFF") break;
          if (led.s != "ON-SOLID" && led.s != "ON") return;
          ++player;
        }
        hostlink::player_light(slot, 15, player ? 1u << (player - 1) : 0);
      }
      return;
    }
    ILOG(kMissing, "gamepad output: %s", describe(v).c_str());
    if (const Value* mode = v.get("LEDMode"); mode && mode->t == Value::kNumber)
      hostlink::player_light(slot, 15, mode->num >= 6 && mode->num <= 9 ? 1u << (mode->num - 6) : 0);
    return;
  }
  if (g_nodes[node].cls == "AppleARMBacklight") {
    ILOG(kMissing, "backlight: %s", describe(v).c_str());
    const Value* level = v.get("DisplayBrightnessSliderPosition");
    if (!level && identity::older() && v.get("backlight-level")) level = v.get("brightness");
    if (level && level->t == Value::kNumber && !level->is_float() && level->num <= 65536)
      hostlink::brightness(static_cast<uint32_t>(level->num));
    if (const Value* display = v.get("DisplayBrightness")) keep_backlight(*display);
    return;
  }
  if (!g_nodes[node].hotplug()) (void)apply_hid_params(v);
  const Value* interval = v.get("ReportInterval");
  if (!interval || interval->t != Value::kNumber) return;
  const MotionSensor* m = motion_sensor_of(node);
  if (!m) return;
  const uint32_t requested_us = static_cast<uint32_t>(interval->integer());
  uint32_t effective_us = requested_us;
  if (m->sensor == hostlink::kCompassMotion && g_latest_compass_motion) {
    const int idx = m->usage == kUsageCompassMotionAccessory ? 1 : 0;
    shm::Hold hold(g_latest_compass_motion->lock);
    g_latest_compass_motion->rate_us[idx] = requested_us;
    g_latest_compass_motion->rate_configured[idx] = true;
    const uint32_t r0 = g_latest_compass_motion->rate_us[0];
    const uint32_t r1 = g_latest_compass_motion->rate_us[1];
    effective_us = (r0 > 0 && r1 > 0) ? std::min(r0, r1) : (r0 > 0 ? r0 : r1);
    hostlink::sensor_interval(m->sensor, effective_us);
  } else {
    hostlink::sensor_interval(m->sensor, effective_us);
  }
  ILOG(kMissing, "motion sensor %d (usage %#x): every %u us (effective %u us)",
       m->sensor, m->usage, requested_us, effective_us);
}

bool motion_sensor_rate_override(int node, uint32_t* out_us) {
  const MotionSensor* m = motion_sensor_of(node);
  if (!m) return false;
  if (m->sensor == hostlink::kCompassMotion && g_latest_compass_motion) {
    const int idx = m->usage == kUsageCompassMotionAccessory ? 1 : 0;
    shm::Hold hold(g_latest_compass_motion->lock);
    if (out_us)
      *out_us = g_latest_compass_motion->rate_configured[idx] ? g_latest_compass_motion->rate_us[idx] : 0;
    return true;
  }
  uint32_t us = 0;
  hostlink::sensor_interval_of(m->sensor, &us);
  if (out_us) *out_us = us;
  return true;
}

bool motion_sensor_is_fastpath(int node) {
  const MotionSensor* m = motion_sensor_of(node);
  return m && (m->sensor == hostlink::kDeviceMotion || m->sensor == hostlink::kCompassMotion);
}

void reset_hid_after_fork() {
  new (&g_hid_lock) std::mutex();
  g_hid.clear();
  g_pointer_buttons.clear();
  g_car_touch_pending.clear();
  g_car_controls_pending.clear();
  g_car_controls_held.clear();
  memset(g_fingers, 0, sizeof g_fingers);
  memset(g_car_fingers, 0, sizeof g_car_fingers);
  g_stylus = {};
  g_trackpad = {};
}

void pointer_event(HidService& d, uint32_t previous, uint32_t buttons, double x, double y, uint64_t timestamp) {
  struct {
    HidEventHeader h;
    HidPointerEventData e;
    struct Button {
      HidEventHeader h;
      uint32_t size, type, options, depth, mask, pressure, clicks, state;
    } children[8];
  } __attribute__((packed)) q{};
  q.h.timestamp = timestamp;
  q.h.sender = registry_id(object_data(d.node));
  q.h.event_count = 1;
  q.e.size = sizeof q.e;
  q.e.type = 17;
  q.e.x = x;
  q.e.y = y;
  q.e.button_mask = buttons;
  for (unsigned i = 0; i < std::size(q.children); ++i) {
    if (!((buttons ^ previous) & (1u << i))) continue;
    uint32_t down = (buttons >> i) & 1;
    decltype(q)::Button b{q.h, sizeof b - sizeof b.h, 2, kHidOptAbsolute, 1, buttons, down << 16, 0x101 + i, down};
    b.h.options = kHidOptAbsolute;
    b.h.event_count = 1;
    q.children[q.h.event_count - 1] = b;
    ++q.h.event_count;
  }
  hid_enqueue(d, &q, sizeof q.h + sizeof q.e + (q.h.event_count - 1) * sizeof q.children[0]);
}

void mouse_report(ButtonSlot& m, uint32_t buttons, float dx, float dy, float sx, float sy, uint64_t ns) {
  HidService& d = *hid_service(m.node);
  uint64_t timestamp = mach_time_of(d.input_time, ns);
  if (buttons != m.buttons || dx || dy) pointer_event(d, m.buttons, buttons, dx, dy, timestamp);
  m.buttons = buttons;
  if (sx || sy) scroll_event(d, -sx, sy, timestamp);
}

bool report_fits(const HidService& d) {
  if (!d.queue || !d.notify_port) return false;
  uint32_t head = __atomic_load_n(d.queue + 1, __ATOMIC_ACQUIRE);
  uint32_t tail = __atomic_load_n(d.queue + 2, __ATOMIC_RELAXED);
  uint32_t free = head > tail ? head - tail : kHidQueueSize - tail + head;
  const Node& n = g_nodes[d.node];
  if (n.car_touch) {
    return free > 16 * (4 + 6 * (sizeof(HidEventHeader) + sizeof(HidDigitizerEventData)));
  }
  constexpr size_t key = 4 + sizeof(HidEventHeader) + sizeof(HidKeyboardEventData);
  if (n.car_controls) {
    constexpr size_t ctrl = std::max(key, 4 + sizeof(HidEventHeader) + sizeof(HidScrollEventData));
    return free > (g_car_controls_held.size() + 3) * ctrl;
  }
  if (n.keyboard >= 0) {
    return free > (g_keyboards[n.keyboard].held.size() + 5) * key;
  }
  if (n.gamepad >= 0) {
    constexpr size_t pad = 4 + sizeof(PadReport);
    return free > 3 * pad + 2 * std::size(kGamepadKeys) * key;
  }
  return free > 3 * 560 + 4 + sizeof(HidEventHeader) + sizeof(HidScrollEventData);
}

void pointer_report(HidService& d, const hostlink::Input& in);

void deliver_report(const hostlink::Input& in) {
  if (in.kind == hostlink::Input::kPointer) return pointer_report(*hid_service(g_mice[in.slot].node), in);
  if (in.kind == hostlink::Input::kTouch) {
    auto& service = *hid_service(g_car_touch.node);
    for (unsigned i = 0; i < 2; ++i) {
      auto& f = g_car_fingers[i];
      bool down = (in.a >> i) & 1;
      float x = down ? in.motion[2 * i] : f.x, y = down ? in.motion[2 * i + 1] : f.y;
      if (down == f.down && (!down || (f.x == x && f.y == y))) continue;
      touch_from_host(service, i, down ? (f.down ? 1 : 0) : 2, x, y, in.time_ns);
    }
    return;
  }
  if (in.kind == hostlink::Input::kKeyboardKey) return keyboard_key(in);
  if (in.kind == hostlink::Input::kGamepad)
    return gamepad_report(g_gamepads[in.slot], in.a, in.motion, in.time_ns);
  if (in.kind == hostlink::Input::kPadTouch) {
    auto& pad = g_gamepads[in.slot];
    pad.contacts = in.a;
    for (int i = 0; i < 4; ++i) pad.touch[i] = (in.a >> (i / 2) & 1) ? in.motion[i] : 0;
    return gamepad_report(pad, pad.buttons, pad.axes, in.time_ns, false, true);
  }
  mouse_report(g_mice[in.slot], in.a, in.motion[0], in.motion[1], in.motion[2], in.motion[3], in.time_ns);
}

void deliver_car_touch(const carplay::TouchFrame& frame) {
  auto& service = *hid_service(g_car_touch.node);
  for (unsigned i = 0; i < carplay::kMaxTouchSlots; ++i) {
    const auto& f = g_car_fingers[i];
    if (!f.down) continue;
    if (!frame.finger[i].down || (frame.restart_mask & (1u << i))) {
      touch_from_host(service, i, 2, f.x, f.y, frame.time_ns);
    }
  }
  for (unsigned i = 0; i < carplay::kMaxTouchSlots; ++i) {
    const auto& f = g_car_fingers[i];
    if (!frame.finger[i].down) continue;
    float x = frame.finger[i].x;
    float y = frame.finger[i].y;
    if (f.down && f.x == x && f.y == y) continue;
    touch_from_host(service, i, f.down ? 1 : 0, x, y, frame.time_ns);
  }
}

void deliver_car_control(const carplay::ControlEvent& ev) {
  HidService& d = *hid_service(g_car_controls.node);
  const uint64_t now_mach = commpage::absolute_time();
  const uint64_t max_skew = commpage::kFrequency * 5ull;
  uint64_t ts = ev.timestamp;
  if (!ts || ts > now_mach + max_skew || (now_mach > max_skew && ts < now_mach - max_skew)) {
    ts = mach_time_of(d.input_time, 0);
  } else {
    if (ts > now_mach) ts = now_mach;
    if (ts < d.input_time) ts = d.input_time;
    d.input_time = ts;
  }
  if (ev.is_scroll) {
    scroll_event(d, static_cast<float>(ev.scroll_x), static_cast<float>(ev.scroll_y),
                 ts, static_cast<float>(ev.scroll_z));
    return;
  }
  uint32_t packed = (static_cast<uint32_t>(ev.page) << 16) | ev.usage;
  auto it = std::find(g_car_controls_held.begin(), g_car_controls_held.end(), packed);
  if (ev.down && it == g_car_controls_held.end()) g_car_controls_held.push_back(packed);
  else if (!ev.down && it != g_car_controls_held.end()) g_car_controls_held.erase(it);
  enqueue_key(d, ev.page, ev.usage, ev.down, ts);
}

bool drain_reports(HidService& d) {
  const Node& n = g_nodes[d.node];
  if (n.car_touch) {
    while (!g_car_touch_pending.empty() && report_fits(d)) {
      deliver_car_touch(g_car_touch_pending.front());
      g_car_touch_pending.pop_front();
    }
    return !g_car_touch_pending.empty() && d.queue && d.notify_port;
  }
  if (n.car_controls) {
    while (!g_car_controls_pending.empty() && report_fits(d)) {
      deliver_car_control(g_car_controls_pending.front());
      g_car_controls_pending.pop_front();
    }
    return !g_car_controls_pending.empty() && d.queue && d.notify_port;
  }
  auto& pending = input_slot(n).pending;
  while (!pending.empty() && report_fits(d)) {
    deliver_report(pending.front());
    pending.pop_front();
  }
  return !pending.empty() && d.queue && d.notify_port;
}

pid_t g_drain_pid;
void* retry_reports(void*) {
  for (unsigned delay = 1000;; delay = std::min(delay * 2, 16000u)) {
    usleep(delay);
    std::lock_guard<std::mutex> hold(g_hid_lock);
    bool blocked = false;
    for (auto& d : g_hid) if (g_nodes[d.node].hotplug()) blocked |= drain_reports(d);
    if (!blocked) {
      g_drain_pid = 0;
      return nullptr;
    }
  }
}

void schedule_drain() {
  if (g_drain_pid == getpid()) return;
  pthread_t thread;
  int err = create_host_thread(&thread, nullptr, retry_reports, nullptr);
  if (err) {
    logf("ikernel: cannot start HID queue recovery (%d)", err);
    return;
  }
  pthread_detach(thread);
  g_drain_pid = getpid();
}

void submit_report(InputSlot& slot, const hostlink::Input& in) {
  if (slot.source != in.source) return;
  HidService& d = *hid_service(slot.node);
  auto& pending = slot.pending;
  if (!pending.empty()) drain_reports(d);
  if (pending.empty() && report_fits(d)) return deliver_report(in);

  constexpr size_t burst = 256;
  if (pending.size() < burst) pending.push_back(in);
  else if (in.kind == hostlink::Input::kKeyboardKey) {
    auto it = std::find_if(pending.begin() + burst, pending.end(), [&](const auto& old) { return old.a == in.a; });
    if (it != pending.end()) pending.erase(it);
    pending.push_back(in);
  } else if (in.kind == hostlink::Input::kGamepad || in.kind == hostlink::Input::kPadTouch ||
             in.kind == hostlink::Input::kTouch) {
    auto it = std::find_if(pending.begin() + burst, pending.end(), [&](const auto& old) { return old.kind == in.kind; });
    if (it != pending.end()) pending.erase(it);
    pending.push_back(in);
  } else if ((pending.back().kind != in.kind || pending.back().a != in.a) && pending.size() < 2 * burst) {
    pending.push_back(in);
  } else {
    auto own = std::find_if(pending.rbegin(), pending.rend(), [&](const hostlink::Input& p) { return p.kind == in.kind; });
    if (own == pending.rend()) {
      pending.push_back(in);
    } else {
      own->time_ns = in.time_ns;
      own->a = in.a;
      for (int i = 0; i < 4; ++i) own->motion[i] += in.motion[i];
    }
  }
  if (d.queue && d.notify_port) schedule_drain();
}

void submit_car_touch(int source, const carplay::TouchFrame& frame) {
  if (g_car_touch.source != source) return;
  HidService& d = *hid_service(g_car_touch.node);
  if (!g_car_touch_pending.empty()) drain_reports(d);
  if (g_car_touch_pending.empty() && report_fits(d)) return deliver_car_touch(frame);
  constexpr size_t burst = 256;
  if (g_car_touch_pending.size() < burst) {
    g_car_touch_pending.push_back(frame);
  } else {
    uint8_t prev_restart = g_car_touch_pending.back().restart_mask;
    g_car_touch_pending.back() = frame;
    g_car_touch_pending.back().restart_mask |= prev_restart;
  }
  if (d.queue && d.notify_port) schedule_drain();
}

void submit_car_control_local(int source, const carplay::ControlEvent& ev) {
  if (g_car_controls.source != source) return;
  HidService& d = *hid_service(g_car_controls.node);
  if (!g_car_controls_pending.empty()) drain_reports(d);
  if (g_car_controls_pending.empty() && report_fits(d)) return deliver_car_control(ev);
  constexpr size_t burst = 256;
  if (g_car_controls_pending.size() < burst) {
    g_car_controls_pending.push_back(ev);
  } else if (!ev.is_scroll) {
    auto it = std::find_if(g_car_controls_pending.begin() + burst, g_car_controls_pending.end(),
                           [&](const carplay::ControlEvent& old) {
                             return !old.is_scroll && old.page == ev.page && old.usage == ev.usage;
                           });
    if (it != g_car_controls_pending.end()) g_car_controls_pending.erase(it);
    g_car_controls_pending.push_back(ev);
  } else {
    auto it = std::find_if(g_car_controls_pending.rbegin(), g_car_controls_pending.rend(),
                           [](const carplay::ControlEvent& old) { return old.is_scroll; });
    if (it != g_car_controls_pending.rend() &&
        static_cast<size_t>(std::distance(g_car_controls_pending.begin(), it.base()) - 1) >= burst) {
      auto sat16 = [](int32_t v) -> int16_t {
        return static_cast<int16_t>(std::clamp(v, -32768, 32767));
      };
      it->scroll_x = sat16(static_cast<int32_t>(it->scroll_x) + ev.scroll_x);
      it->scroll_y = sat16(static_cast<int32_t>(it->scroll_y) + ev.scroll_y);
      it->scroll_z = sat16(static_cast<int32_t>(it->scroll_z) + ev.scroll_z);
      it->timestamp = ev.timestamp;
    } else {
      g_car_controls_pending.push_back(ev);
    }
  }
  if (d.queue && d.notify_port) schedule_drain();
}

void open_input(HidService& d) {
  const Node& n = g_nodes[d.node];
  if (!n.hotplug() || !d.queue || !d.notify_port || !published(n)) return;
  if (n.car_touch) {
    bool held[carplay::kMaxTouchSlots]{};
    for (unsigned i = 0; i < carplay::kMaxTouchSlots; ++i) {
      held[i] = g_car_fingers[i].down;
      g_car_fingers[i].down = false;
    }
    for (unsigned i = 0; i < carplay::kMaxTouchSlots; ++i) {
      auto& f = g_car_fingers[i];
      if (held[i]) touch_from_host(d, i, 0, f.x, f.y, 0);
    }
  } else if (n.car_controls) {
    for (uint32_t key : g_car_controls_held)
      enqueue_key(d, key >> 16, key & 0xffffu, true, mach_time_of(d.input_time, 0));
  } else if (n.mouse >= 0) {
    auto& m = g_mice[n.mouse];
    if (m.buttons) pointer_event(d, 0, m.buttons, 0, 0, mach_time_of(d.input_time, 0));
  } else if (n.gamepad >= 0) {
    auto& p = g_gamepads[n.gamepad];
    gamepad_report(p, p.buttons, p.axes, 0, true);
  } else {
    enqueue_key(d, kUsagePageKeyboard, kUsageKeyboardPower, true);
    for (uint32_t key : g_keyboards[n.keyboard].held) enqueue_key(d, key >> 16, key & 0xffff, true);
  }
  if (drain_reports(d)) schedule_drain();
}

void hotplug_device(InputSlot& m, int source, const hostlink::DeviceInfo* next, uint32_t generation = 0) {
  bool present = next && (next->flags & 1);
  if (m.node < 0 || (!present && m.source != source && (m.source != -1 || !next))) return;
  std::lock_guard<std::mutex> hold(g_iter_lock);
  const Node& node = g_nodes[m.node];
  auto& info = g_inputs->device(node);
  bool had, same;
  {
    shm::Hold guard(g_inputs->lock);
    had = info.flags & 1;
    same = had && present && info.vendor == next->vendor && info.product == next->product &&
           !strcmp(info.uuid, next->uuid) && !strcmp(info.name, next->name);
  }
  if (!had && !present) return;
  bool owner_changed = m.source != source;
  if (!same || owner_changed) {
    m.pending.clear();
    if (node.car_touch) {
      g_car_touch_pending.clear();
      for (unsigned i = 0; i < carplay::kMaxTouchSlots; ++i) {
        auto& f = g_car_fingers[i];
        if (f.down) touch_from_host(*hid_service(m.node), i, 3, f.x, f.y, 0);
      }
    } else if (node.car_controls) {
      g_car_controls_pending.clear();
      HidService& d = *hid_service(m.node);
      for (uint32_t key : g_car_controls_held)
        enqueue_key(d, key >> 16, key & 0xffffu, false, mach_time_of(d.input_time, 0));
      g_car_controls_held.clear();
    } else if (node.keyboard >= 0) {
      if (had && (!same || m.source >= 0)) release_keyboard(node.keyboard);
      hostlink::keyboard_leds(node.keyboard, present ? source : -1, g_keyboards[node.keyboard].leds);
    } else if (node.gamepad >= 0) {
      const float neutral[6] = {};
      auto& pad = g_gamepads[node.gamepad];
      bool touched = pad.contacts != 0;
      pad.contacts = pad.sequence = 0;
      std::fill_n(pad.touch, 4, 0.f);
      if (m.source >= 0) gamepad_report(pad, 0, neutral, 0, false, touched);
      if (had && !same) hostlink::gamepad_owner(node.gamepad, -1);
      if (present) {
        hostlink::gamepad_owner(node.gamepad, source, generation);
        if (same) {
          shm::Hold guard(g_inputs->lock);
          const auto& settings = g_inputs->settings[node.gamepad];
          if (settings.color >= 0) hostlink::gamepad_color(node.gamepad, settings.color);
          if (!settings.motion) hostlink::gamepad_motion(node.gamepad, false);
        }
      }
    } else if (node.user_pointer) {
    } else if (node.mouse >= 0) {
      auto& mouse = g_mice[node.mouse];
      if (mouse.buttons) mouse_report(mouse, 0, 0, 0, 0, 0, 0);
      mouse.buttons = 0;
    }
  }
  if (had && !same) {
    HidService& d = *hid_service(m.node);
    d.queue = nullptr;
    d.notify_port = 0;
    d.owner = UINT64_MAX;
    service_changed(m.node, false);
  }
  {
    shm::Hold guard(g_inputs->lock);
    if (had && !same) {
      ++g_inputs->generation(node);
    }
    if (node.gamepad >= 0 && had && !same) {
      g_inputs->settings[node.gamepad] = {};
    }
    info = present ? *next : hostlink::DeviceInfo{};
  }
  if (node.keyboard >= 0 && same && owner_changed && m.source >= 0)
    enqueue_key(*hid_service(m.node), kUsagePageKeyboard, kUsageKeyboardPower, true);
  m.source = present ? source : -1;
  if (present && !same) service_changed(m.node, true);
  if (!same || owner_changed)
    ILOG(kMissing, "%s %d %s (VID %04x PID %04x)",
         node.car_touch ? "external touch" : node.car_controls ? "car controls" :
         node.user_pointer ? "user pointer" :
         node.keyboard >= 0 ? "keyboard" : node.gamepad >= 0 ? "gamepad" : "mouse",
         (node.car_touch || node.car_controls || node.user_pointer) ? 0 :
         node.keyboard >= 0 ? node.keyboard : node.gamepad >= 0 ? node.gamepad : node.mouse,
         !present ? "detached" : same ? "synced" : "attached",
         present ? next->vendor : 0, present ? next->product : 0);
}

bool set_pointer_buttons(int source, uint32_t mask) {
  for (auto it = g_pointer_buttons.begin(); it != g_pointer_buttons.end(); ++it) {
    if (it->source != source) continue;
    if (mask) it->mask = mask;
    else g_pointer_buttons.erase(it);
    return true;
  }
  if (mask) g_pointer_buttons.push_back({source, mask});
  return false;
}

void pointer_from_host(HidService& d, double dx, double dy, uint64_t time_ns, bool absolute = false,
                       uint32_t tap = 0);

void pointer_report(HidService& d, const hostlink::Input& in) {
  set_pointer_buttons(in.source, in.a & kPointerButtonMask);
  pointer_from_host(d, in.x, in.y, in.time_ns, (in.b & 1) != 0);
}

void pointer_from_host(HidService& d, double dx, double dy, uint64_t time_ns, bool absolute,
                       uint32_t tap) {
  uint32_t button_mask = tap | (g_trackpad.dragging ? 1u : 0u);
  for (const auto& p : g_pointer_buttons) button_mask |= p.mask;
  struct Child {
    HidEventHeader h;
    HidButtonEventData e;
  } __attribute__((packed));
  struct {
    HidEventHeader h;
    HidPointerEventData e;
    Child children[kPointerButtonCount];
  } __attribute__((packed)) q{};
  q.h.timestamp = mach_time_of(d.input_time, time_ns);
  q.h.sender = registry_id(object_data(d.node));
  q.h.options = absolute ? kHidOptAbsolute : 0;
  q.h.event_count = 1;
  q.e.size = sizeof q.e;
  q.e.type = 17;
  q.e.options = absolute ? kHidOptAbsolute : 0;
  q.e.x = absolute ? (dx < 0.0 ? 0.0 : dx > 1.0 ? 1.0 : dx) : dx;
  q.e.y = absolute ? (dy < 0.0 ? 0.0 : dy > 1.0 ? 1.0 : dy) : dy;
  q.e.z = 0.0;
  q.e.button_mask = button_mask;
  const uint32_t changed = d.pointer_buttons ^ button_mask;
  d.pointer_buttons = button_mask;
  uint32_t n = 0;
  for (uint32_t bit = 0; bit < kPointerButtonCount && (changed >> bit); ++bit) {
    const uint32_t mask = 1u << bit;
    if (!(changed & mask)) continue;
    HidButtonEventData button{};
    button.size = sizeof button;
    button.type = 2;
    button.options = kHidOptAbsolute;
    button.depth = 1;
    button.mask = button_mask;
    button.number = bit + 1;
    button.clicks = 1;
    button.state = (button_mask & mask) != 0;
    button.pressure = button.state << 16;
    q.children[n++].e = button;
  }
  q.h.event_count += n;
  for (uint32_t i = 0; i < n; ++i) {
    q.children[i].h = q.h;
    q.children[i].h.options = kHidOptAbsolute;
  }
  hid_enqueue(d, &q, sizeof q.h + sizeof q.e + n * sizeof(Child));
}

struct ButtonReport { uint64_t timestamp; bool down; };
struct UserPointerReport {
  uint64_t time_ns;
  double x, y;
  uint32_t buttons;
  int source;
};
struct ButtonReports {
  shm::Lock lock;
  std::atomic<uint32_t> changed;
  std::atomic<uint32_t> orientation;
  uint32_t head, count;
  ButtonReport pending[32];
  hostlink::DeviceInfo display;
  carplay::TouchQueue touches;
  hostlink::DeviceInfo controls_display;
  carplay::ControlQueue controls;
  int controls_touch_source;
  hostlink::DeviceInfo pointer_device;
  int32_t pointer_producer_pid;
  int pointer_source;
  int pointer_next_source;
  uint32_t pointer_head, pointer_count;
  UserPointerReport pointer_pending[32];
};
ButtonReports* g_buttons;
pid_t g_button_reader;

std::map<uint32_t, std::set<int>> g_key_sources;

void panel_key(uint32_t key, bool down) {
  const uint32_t page = key >> 16, usage = key & 0xffff;
  HidService* d = (page == kUsagePageKeyboard)
                      ? hid_service_for(kUsagePageGenericDesktop, kUsageKeyboard)
                      : nullptr;
  if (!d) d = hid_service_for(kUsagePageConsumer, kUsageConsumerControl);
  if (d) {
    if (page == kUsagePageConsumer && usage == 0x40 && !down) home_cores::begin();
    enqueue_key(*d, page, usage, down);
  }
}

void input_from_host(const hostlink::Input& in) {
  std::lock_guard<std::mutex> hold(g_hid_lock);
  if (in.kind == hostlink::Input::kKeyboard) return hotplug_device(g_keyboards[in.slot], in.source, in.device);
  if (in.kind == hostlink::Input::kKeyboardKey) {
    if (valid_key(in.a)) submit_report(g_keyboards[in.slot], in);
    return;
  }
  if (in.kind == hostlink::Input::kMouseDevice) return hotplug_device(g_mice[in.slot], in.source, in.device);
  if (in.kind == hostlink::Input::kGamepadDevice) return hotplug_device(g_gamepads[in.slot], in.source, in.device, in.a);
  if (in.kind == hostlink::Input::kGamepad || in.kind == hostlink::Input::kPadTouch ||
      in.kind == hostlink::Input::kPadSensor) {
    auto& pad = g_gamepads[in.slot];
    if (pad.source != in.source) return;
    unsigned flags = g_inputs->gamepads[in.slot].flags;
    if (in.kind == hostlink::Input::kPadTouch && (!(flags & kPadSurface) || in.a > 7)) return;
    int count = in.kind == hostlink::Input::kGamepad ? 6 : in.kind == hostlink::Input::kPadTouch ? 4 : 3;
    for (int i = 0; i < count; ++i) if (!std::isfinite(in.motion[i])) return;
    if (in.kind == hostlink::Input::kPadSensor) {
      unsigned sensor = in.a == hostlink::kAccelerometer ? kPadAccel : in.a == hostlink::kGyro ? kPadGyro : 0;
      if ((flags & sensor) && g_inputs->settings[in.slot].motion && pad.pending.empty() && report_fits(*hid_service(pad.node)))
        pad_sensor(pad, in);
      return;
    }
    return submit_report(pad, in);
  }
  if (in.kind == hostlink::Input::kMouse) {
    for (int i = 0; i < 4; ++i) if (!std::isfinite(in.motion[i])) return;
    return submit_report(g_mice[in.slot], in);
  }
  if (in.kind == hostlink::Input::kDisconnected) {
    for (auto it = g_key_sources.begin(); it != g_key_sources.end();) {
      it->second.erase(in.source);
      if (it->second.empty()) {
        panel_key(it->first, false);
        it = g_key_sources.erase(it);
      } else {
        ++it;
      }
    }
    if ((g_stylus.in_range || g_stylus.touching) && g_stylus.source == in.source) {
      HidService* s = hid_service_for(kUsagePageDigitizer, kUsageStylus);
      if (!s) s = hid_service_for(kUsagePageDigitizer, kUsageTouchScreen);
      if (s) stylus_from_host(*s, 6, 0, g_stylus.x, g_stylus.y, 0.f, 0.f, 0.f, 0);
      else g_stylus = {};
    }
    for (auto& k : g_keyboards) hotplug_device(k, in.source, nullptr);
    for (auto& m : g_mice) hotplug_device(m, in.source, nullptr);
    for (auto& pad : g_gamepads) hotplug_device(pad, in.source, nullptr);
    HidService* d = hid_service_for(kUsagePageDigitizer, kUsageTouchScreen);
    if (!d) d = hid_service_for(kUsagePageDigitizer, kUsageTouchPad);
    if (d) {
      for (uint32_t i = 0; i < 5; ++i) {
        auto& f = g_fingers[i];
        if (f.down && f.source == in.source) touch_from_host(*d, i, 3, f.x, f.y, 0);
      }
    }
    bool release = false;
    if (g_trackpad.source == in.source) {
      release = g_trackpad.dragging;
      g_trackpad = {};
    }
    for (auto& m : g_mice)
      std::erase_if(m.pending, [&](const hostlink::Input& p) {
        return p.kind == hostlink::Input::kPointer && p.source == in.source;
      });
    if (set_pointer_buttons(in.source, 0) || release) {
      if (HidService* p = pointer_service()) pointer_from_host(*p, 0.0, 0.0, 0);
    }
    return;
  }
  if (in.kind == hostlink::Input::kStylus) {
    HidService* s = hid_service_for(kUsagePageDigitizer, kUsageStylus);
    if (!s) s = hid_service_for(kUsagePageDigitizer, kUsageTouchScreen);
    if (!s || !s->queue || !s->notify_port) return;
    if (in.a == 7) {
      pencil_tap_from_host(*s, in.time_ns);
      return;
    }
    if (in.a == 3) {
      if (g_stylus.touching || (g_stylus.in_range && g_stylus.source != in.source)) {
        stylus_from_host(*s, 6, 0, g_stylus.x, g_stylus.y, 0.f, 0.f, 0.f, in.time_ns);
      }
      g_stylus.source = in.source;
    } else if (in.a == 0) {
      if ((g_stylus.in_range || g_stylus.touching) && g_stylus.source != in.source) {
        stylus_from_host(*s, 6, 0, g_stylus.x, g_stylus.y, 0.f, 0.f, 0.f, in.time_ns);
      }
      g_stylus.source = in.source;
    } else if (g_stylus.source != in.source) {
      return;
    }
    stylus_from_host(*s, in.a, in.b, in.x, in.y, in.pressure, in.altitude, in.azimuth, in.time_ns);
    return;
  }
  if (in.kind == hostlink::Input::kTouch || in.kind == hostlink::Input::kTrackpad) {
    HidService* d = nullptr;
    if (in.kind == hostlink::Input::kTouch) {
      d = hid_service_for(kUsagePageDigitizer, kUsageTouchScreen);
      if (!d) d = hid_service_for(kUsagePageDigitizer, kUsageTouchPad);
    }
    if (d) {
      if (!d->queue || !d->notify_port || in.a >= 5) return;
      auto& f = g_fingers[in.a];
      if (in.b == 4) {
        touch_from_host(*d, in.a, in.b, in.x, in.y, in.time_ns);
        return;
      }
      if (in.b == 0) {
        if (f.down) touch_from_host(*d, in.a, 3, f.x, f.y, in.time_ns);
        f.source = in.source;
      } else if (f.source != in.source) return;
      touch_from_host(*d, in.a, in.b, in.x, in.y, in.time_ns);
    } else {
      if (in.kind == hostlink::Input::kTouch) {
        static const int digitizer = [] {
          int n = hid_node_of(kUsagePageDigitizer, kUsageTouchScreen);
          return n >= 0 ? n : hid_node_of(kUsagePageDigitizer, kUsageTouchPad);
        }();
        if (digitizer >= 0) return;
      }
      HidService* p = hid_service_for(kUsagePageGenericDesktop, kUsagePointer);
      if (!p || in.a > 1) return;
      const uint32_t fi = in.a;
      const float cx = in.x < 0 ? 0 : in.x > 1 ? 1 : in.x;
      const float cy = in.y < 0 ? 0 : in.y > 1 ? 1 : in.y;
      auto rotate_delta = [](double raw_dx, double raw_dy, double* out_dx, double* out_dy) {
        if (g_touch_rotate == 90) { *out_dx = -raw_dy; *out_dy = raw_dx; }
        else if (g_touch_rotate == 180) { *out_dx = -raw_dx; *out_dy = -raw_dy; }
        else if (g_touch_rotate == 270) { *out_dx = raw_dy; *out_dy = -raw_dx; }
        else { *out_dx = raw_dx; *out_dy = raw_dy; }
      };
      const uint64_t when = in.time_ns ? in.time_ns : now_ns();
      auto finish_sample = [&] {
        g_trackpad.pending = false;
        const double sx = g_trackpad.scroll_x, sy = g_trackpad.scroll_y;
        const double slop = g_trackpad.scrolling ? 0.5 : 4.0;
        if (sx * sx + sy * sy <= slop * slop) return;
        g_trackpad.moved = g_trackpad.scrolling = true;
        constexpr double kWheelPerPixel = -1.0 / 40.0;
        scroll_event(*p, static_cast<float>(sx * kWheelPerPixel), static_cast<float>(sy * kWheelPerPixel),
                     mach_time_of(p->input_time, g_trackpad.sample_ns));
        g_trackpad.scroll_x = g_trackpad.scroll_y = 0.0;
      };
      if (in.b == 0) {
        if (!g_trackpad.down[0] && !g_trackpad.down[1]) {
          g_trackpad.tap_drag = fi == 0 && g_trackpad.source == in.source && g_trackpad.last_tap_ns &&
                                when > g_trackpad.last_tap_ns && when - g_trackpad.last_tap_ns < 300'000'000ULL;
          g_trackpad.down_ns = when;
          g_trackpad.source = in.source;
          g_trackpad.moved = false;
          g_trackpad.two_finger = false;
          g_trackpad.dragging = false;
          g_trackpad.pending = false;
        } else if (g_trackpad.source != in.source) {
          return;
        } else {
          if (g_trackpad.dragging) {
            g_trackpad.dragging = false;
            pointer_from_host(*p, 0.0, 0.0, in.time_ns);
          }
          g_trackpad.two_finger = true;
          g_trackpad.scrolling = false;
          g_trackpad.scroll_x = g_trackpad.scroll_y = 0.0;
        }
        g_trackpad.start_x[fi] = cx;
        g_trackpad.start_y[fi] = cy;
        g_trackpad.down[fi] = true;
        g_trackpad.last_x[fi] = cx;
        g_trackpad.last_y[fi] = cy;
      } else if (!g_trackpad.down[fi] || g_trackpad.source != in.source) {
        return;
      } else if (in.b == 1) {
        const double raw_dx = static_cast<double>(cx - g_trackpad.last_x[fi]) * kPanelWidth;
        const double raw_dy = static_cast<double>(cy - g_trackpad.last_y[fi]) * kPanelHeight;
        g_trackpad.last_x[fi] = cx;
        g_trackpad.last_y[fi] = cy;
        double dx = 0.0, dy = 0.0;
        rotate_delta(raw_dx, raw_dy, &dx, &dy);
        if (g_trackpad.two_finger) {
          if (!g_trackpad.down[1 - fi]) return;
          const double tx = (cx - g_trackpad.start_x[fi]) * kPanelWidth;
          const double ty = (cy - g_trackpad.start_y[fi]) * kPanelHeight;
          if (tx * tx + ty * ty > 8 * 8) g_trackpad.moved = true;

          if (g_trackpad.pending && (g_trackpad.sample_ns != in.time_ns || g_trackpad.pending_finger == fi))
            finish_sample();
          g_trackpad.scroll_x += dx * 0.5;
          g_trackpad.scroll_y += dy * 0.5;
          if (g_trackpad.pending) {
            finish_sample();
          } else {
            g_trackpad.pending = true;
            g_trackpad.pending_finger = fi;
            g_trackpad.sample_ns = in.time_ns;
            if (!in.time_ns) finish_sample();
          }
          return;
        }
        if (fi == 0 && !g_trackpad.moved) {
          const double tx = static_cast<double>(cx - g_trackpad.start_x[fi]) * kPanelWidth;
          const double ty = static_cast<double>(cy - g_trackpad.start_y[fi]) * kPanelHeight;
          if (tx * tx + ty * ty <= 64.0) {
            if (g_trackpad.tap_drag) return;
          } else {
            if (g_trackpad.tap_drag) rotate_delta(tx, ty, &dx, &dy);
            if (g_trackpad.tap_drag ||
                (when >= g_trackpad.down_ns && when - g_trackpad.down_ns >= 350'000'000ULL)) {
              g_trackpad.dragging = true;
              pointer_from_host(*p, 0.0, 0.0, in.time_ns);
            }
            g_trackpad.moved = true;
          }
        }
        if (fi == 0 && (dx != 0.0 || dy != 0.0)) {
          pointer_from_host(*p, dx * 0.85, dy * 0.85, in.time_ns);
        }
      } else {
        if (g_trackpad.pending && in.b == 2) finish_sample();
        g_trackpad.pending = false;
        if (in.b == 3) g_trackpad.moved = true;
        g_trackpad.down[fi] = false;
        if (!g_trackpad.down[0] && !g_trackpad.down[1]) {
          const bool tap = (in.b == 2 && !g_trackpad.moved);
          if (g_trackpad.dragging) {
            g_trackpad.dragging = false;
            pointer_from_host(*p, 0.0, 0.0, in.time_ns);
            g_trackpad.last_tap_ns = 0;
          } else if (tap) {
            const uint32_t btn = g_trackpad.two_finger ? 2 : 1;
            pointer_from_host(*p, 0.0, 0.0, in.time_ns, false, btn);
            pointer_from_host(*p, 0.0, 0.0, in.time_ns);
            g_trackpad.last_tap_ns = g_trackpad.two_finger ? 0 : when;
          } else {
            g_trackpad.last_tap_ns = 0;
          }
          g_trackpad.two_finger = false;
        }
      }
    }
  } else if (in.kind == hostlink::Input::kKey && in.a == (kUsagePageTelephony << 16 | kUsageRinger)) {
    const bool ring = in.b != 0;
    if (ring != g_ringer_on) {
      g_ringer_on = ring;
      if (HidService* d = hid_service_for(kUsagePageTelephony, kUsageTelephonyPhone))
        enqueue_key(*d, kUsagePageTelephony, kUsageRinger, g_ringer_on);
    }
  } else if (in.kind == hostlink::Input::kKey) {
    const uint32_t page = in.a >> 16, usage = in.a & 0xffff;
    if ((page == kUsagePageKeyboard && usage <= 0xff) ||
        (page == kUsagePageConsumer && usage <= 0x3ff)) {
      if (in.b) {
        g_key_sources[in.a].insert(in.source);
      } else if (auto it = g_key_sources.find(in.a); it != g_key_sources.end()) {
        it->second.erase(in.source);
        if (!it->second.empty()) return;
        g_key_sources.erase(it);
      }
    }
    panel_key(in.a, in.b != 0);
  } else if (in.kind == hostlink::Input::kPointer) {
    if (HidService* p = pointer_service()) {
      const int mouse = g_nodes[p->node].mouse;
      auto* pending = mouse >= 0 ? &g_mice[mouse].pending : nullptr;
      if (pending && !pending->empty()) drain_reports(*p);
      if (pending && (!pending->empty() || !report_fits(*p))) {
        hostlink::Input held = in;
        held.slot = static_cast<unsigned>(mouse);
        constexpr size_t burst = 256;
        auto ours = [&](const hostlink::Input& p) { return p.kind == hostlink::Input::kPointer && p.source == in.source; };
        if (pending->size() < burst) {
          pending->push_back(held);
        } else if (ours(pending->back()) && pending->back().a == in.a && pending->back().b == in.b) {
          pending->back() = held;
        } else if (pending->size() < 2 * burst) {
          pending->push_back(held);
        } else {
          auto last = std::find_if(pending->rbegin(), pending->rend(), ours);
          if (last != pending->rend()) *last = held;
          else pending->push_back(held);
        }
        if (p->queue && p->notify_port) schedule_drain();
      } else {
        pointer_report(*p, in);
      }
    }
  } else if (in.kind == hostlink::Input::kWheel) {
    HidService* d = hid_service_for(kUsagePageGenericDesktop, kUsagePointer);
    if (!d) d = hid_service_for(kUsagePageConsumer, kUsageConsumerControl);
    if (d && fabsf(in.x) < 4096 && fabsf(in.y) < 4096)
      scroll_event(*d, in.x, in.y, mach_time_of(d->input_time, 0));
  } else if (in.kind == hostlink::Input::kSensor) {
    for (const auto& m : kMotionSensors) {
      if (m.sensor != static_cast<int>(in.a)) continue;
      if (m.sensor == hostlink::kOrientation) {
        uint32_t orient = static_cast<uint32_t>(in.x);
        const bool synthetic = in.y != 0.f;
        const bool seed_only = in.z != 0.f;
        if (!synthetic && orient >= 1 && orient <= 6 && g_buttons)
          g_buttons->orientation.store(orient, std::memory_order_release);
        if (!seed_only) {
          if (HidService* d = hid_service_for(m.page, m.usage))
            orientation_from_host(*d, orient, in.time_ns);
        }
        return;
      }
      HidService* d = hid_service_for(m.page, m.usage);
      if (!d) return;
      if (m.sensor == hostlink::kAmbientLight) {
        ambient_light_from_host(*d, in.x, in.y, in.z, in.time_ns);
        return;
      }
      const double k = m.sensor == hostlink::kGyro ? 180 / M_PI : 1;
      motion_from_host(*d, m.event_type, in.x * k, in.y * k, in.z * k, in.time_ns);
    }
  } else if (in.kind == hostlink::Input::kDeviceMotion) {
    static size_t motion_cached_nodes = 0;
    static int motion_node = -1;
    if (motion_cached_nodes != g_nodes.size()) {
      motion_cached_nodes = g_nodes.size();
      motion_node = hid_node_of(kUsagePageAppleVendorMotion, kUsageDeviceMotion);
    }
    if (motion_node >= 0) device_motion_from_host(motion_node, in.motion, in.time_ns);
  } else if (in.kind == hostlink::Input::kCompassMotion) {
    static size_t compass_cached_nodes = 0;
    static int compass_node_04 = -1, compass_node_08 = -1;
    if (compass_cached_nodes != g_nodes.size()) {
      compass_cached_nodes = g_nodes.size();
      compass_node_04 = hid_node_of(kUsagePageAppleVendorMotion, kUsageCompassMotion);
      compass_node_08 = hid_node_of(kUsagePageAppleVendorMotion, kUsageCompassMotionAccessory);
    }
    if (compass_node_04 >= 0 || compass_node_08 >= 0)
      compass_motion_from_host(compass_node_04, compass_node_08, in.motion, in.b, in.time_ns);
  }
}

int32_t submit_button(ButtonReport report) {
  shm::Hold hold(g_buttons->lock);
  const size_t capacity = std::size(g_buttons->pending);
  if (g_buttons->count == capacity) return kIOReturnNoSpace;
  g_buttons->pending[(g_buttons->head + g_buttons->count) % capacity] = report;
  ++g_buttons->count;
  shm::wake_all(&g_buttons->changed);
  return 0;
}

void* deliver_buttons(void*) {
  const char* base = strrchr(g_exe_path, '/');
  const bool display_owner =
      (g_car_touch.node >= 0 || g_car_controls.node >= 0 || g_user_pointer.node >= 0) &&
      !strcmp(base ? base + 1 : g_exe_path, "backboardd");
  int source = -1;
  int controls_source = -1;
  int controls_owner_gen = 0;
  int pointer_source = -1;
  for (;;) {
    ButtonReport report{};
    carplay::ControlEvent car_report{};
    UserPointerReport ptr_report{};
    hostlink::DeviceInfo display{};
    hostlink::DeviceInfo controls_display{};
    hostlink::DeviceInfo pointer_display{};
    carplay::TouchFrame frame{};
    bool same_owner_republish = false;
    const uint32_t seen = g_buttons->changed.load();
    enum { Idle, Button, Display, ControlsDisplay, CarControl, Touch, PointerDevice, PointerMove } action = Idle;
    {
      shm::Hold hold(g_buttons->lock);
      if (g_buttons->count) {
        report = g_buttons->pending[g_buttons->head];
        g_buttons->head = (g_buttons->head + 1) % std::size(g_buttons->pending);
        --g_buttons->count;
        action = Button;
      } else if (display_owner && g_user_pointer.node >= 0 && pointer_source != g_buttons->pointer_source) {
        pointer_source = g_buttons->pointer_source;
        pointer_display = g_buttons->pointer_device;
        action = PointerDevice;
      } else if (display_owner && pointer_source > 0 && g_buttons->pointer_count) {
        ptr_report = g_buttons->pointer_pending[g_buttons->pointer_head];
        g_buttons->pointer_head = (g_buttons->pointer_head + 1) % std::size(g_buttons->pointer_pending);
        --g_buttons->pointer_count;
        if (ptr_report.source == pointer_source) action = PointerMove;
        else continue;
      } else if (display_owner && source != g_buttons->touches.source) {
        source = g_buttons->touches.source;
        display = g_buttons->display;
        action = Display;
      } else if (display_owner && g_car_controls.node >= 0 && controls_source != g_buttons->controls.source) {
        const int prev_owner_gen = controls_owner_gen;
        controls_source = g_buttons->controls.source;
        controls_owner_gen = g_buttons->controls.owner_gen;
        controls_display = g_buttons->controls_display;
        same_owner_republish = (prev_owner_gen != 0 && controls_owner_gen == prev_owner_gen && controls_source != 0);
        action = ControlsDisplay;
      } else if (display_owner && controls_source && g_buttons->controls.pop(car_report)) {
        if (car_report.owner_gen == controls_owner_gen) action = CarControl;
        else continue;
      } else if (display_owner && source && g_buttons->touches.pop(frame)) {
        action = Touch;
      }
    }
    if (action == Idle) {
      shm::wait(&g_buttons->changed, seen, -1);
      continue;
    }
    std::lock_guard<std::mutex> hold(g_hid_lock);
    static constexpr int kUserPointerSourceTag = 0x40000000;
    if (action == PointerDevice) {
      if (!pointer_source || g_user_pointer.source >= 0) {
        if (g_user_pointer.source >= 0 &&
            set_pointer_buttons(kUserPointerSourceTag | g_user_pointer.source, 0)) {
          if (auto* d = hid_service(g_user_pointer.node))
            pointer_from_host(*d, 0.0, 0.0, now_ns());
        }
        hotplug_device(g_user_pointer, g_user_pointer.source, nullptr);
      }
      if (pointer_source) hotplug_device(g_user_pointer, pointer_source, &pointer_display);
    } else if (action == PointerMove) {
      if (g_user_pointer.source == ptr_report.source) {
        set_pointer_buttons(kUserPointerSourceTag | ptr_report.source,
                            ptr_report.buttons & kPointerButtonMask);
        if (auto* d = hid_service(g_user_pointer.node))
          pointer_from_host(*d, ptr_report.x, ptr_report.y, ptr_report.time_ns, true);
      }
    } else if (action == Display) {
      if (!source || g_car_touch.source >= 0) hotplug_device(g_car_touch, g_car_touch.source, nullptr);
      if (source) hotplug_device(g_car_touch, source, &display);
    } else if (action == ControlsDisplay) {
      std::deque<carplay::ControlEvent> saved_pending;
      std::vector<uint32_t> saved_held;
      if (same_owner_republish) {
        saved_pending = std::move(g_car_controls_pending);
        saved_held = g_car_controls_held;
      }
      if (!controls_source || g_car_controls.source >= 0)
        hotplug_device(g_car_controls, g_car_controls.source, nullptr);
      if (controls_source) hotplug_device(g_car_controls, controls_source, &controls_display);
      if (same_owner_republish) {
        g_car_controls_held = std::move(saved_held);
        g_car_controls_pending = std::move(saved_pending);
      }
    } else if (action == CarControl) {
      submit_car_control_local(controls_source, car_report);
    } else if (action == Touch) {
      submit_car_touch(source, frame);
    } else if (auto* d = hid_service_for(kUsagePageConsumer, kUsageConsumerControl)) {
      enqueue_key(*d, kUsagePageConsumer, 0x40, report.down, report.timestamp);
    }
  }
}

bool prop_bool_value(const Value& props, const char* key, bool* out) {
  const Value* v = props.get(key);
  if (!v) return false;
  if (v->t == Value::kBool) { *out = v->b; return true; }
  if (v->t == Value::kNumber) { *out = v->num != 0; return true; }
  return false;
}

int32_t create_car_touch(Connection& cn, const Value& props, const Value& descriptor) {
  auto* uuid = props.get("displayUUID");
  auto* transport = props.get("Transport");
  bool is_car = false;
  carplay::TouchLayout layout{};
  if (g_car_touch.node < 0 || !transport || transport->t != Value::kString ||
      !prop_bool_value(props, "isCarPlayDevice", &is_car) || !uuid || uuid->t != Value::kString ||
      !carplay::accepts_display(g_exe_path, transport->s, is_car, uuid->s) ||
      !carplay::parse_descriptor(descriptor.s, &layout)) return kIOReturnUnsupported;
  hostlink::DeviceInfo display{};
  display.flags = 1;
  bool approved = false;
  if (prop_bool_value(props, "isApprovedCarPlayDevice", &approved))
    display.flags |= kCarHasApproval | (approved ? kCarApproved : 0);
  memcpy(display.uuid, uuid->s.c_str(), uuid->s.size() + 1);
  if (auto* p = props.get("Product"); p && p->t == Value::kString)
    snprintf(display.name, sizeof display.name, "%s", p->s.c_str());
  if (auto* v = props.get("VendorID"); v && v->t == Value::kNumber) display.vendor = v->num;
  if (auto* v = props.get("ProductID"); v && v->t == Value::kNumber) display.product = v->num;
  auto touch = std::make_unique<CarTouchConn>();
  touch->layout = layout;
  const int32_t self = proc::self_pid();
  shm::Hold hold(g_buttons->lock);
  const int touch_source = g_buttons->touches.attach(self);
  touch->source = touch_source;
  cn.car_touch = std::move(touch);
  g_buttons->display = display;
  if (g_buttons->controls.source && g_buttons->controls.producer_pid == self) {
    if (!g_buttons->controls_display.uuid[0]) {
      memcpy(g_buttons->controls_display.uuid, display.uuid, sizeof g_buttons->controls_display.uuid);
      g_buttons->controls_touch_source = touch_source;
      g_buttons->controls.publish();
    } else if (strcmp(g_buttons->controls_display.uuid, display.uuid) == 0) {
      g_buttons->controls_touch_source = touch_source;
    }
  }
  shm::wake_all(&g_buttons->changed);
  return 0;
}

int32_t create_car_buttons(Connection& cn, const Value& props, const Value& descriptor) {
  auto* transport = props.get("Transport");
  bool is_car = false;
  carplay::ButtonLayout layout{};
  if (g_car_controls.node < 0 || !transport || transport->t != Value::kString ||
      !prop_bool_value(props, "isCarPlayDevice", &is_car) ||
      !carplay::accepts_button_device(g_exe_path, transport->s, is_car) ||
      !carplay::parse_button_descriptor(descriptor.s, &layout))
    return kIOReturnUnsupported;
  hostlink::DeviceInfo ctrl{};
  ctrl.flags = 1;
  bool approved = false;
  if (prop_bool_value(props, "isApprovedCarPlayDevice", &approved))
    ctrl.flags |= kCarHasApproval | (approved ? kCarApproved : 0);
  bool has_explicit_uuid = false;
  if (auto* u = props.get("displayUUID"); u && u->t == Value::kString && u->s.size() < sizeof ctrl.uuid) {
    memcpy(ctrl.uuid, u->s.c_str(), u->s.size() + 1);
    has_explicit_uuid = ctrl.uuid[0] != 0;
  }
  if (auto* p = props.get("Product"); p && p->t == Value::kString)
    snprintf(ctrl.name, sizeof ctrl.name, "%s", p->s.c_str());
  if (auto* v = props.get("VendorID"); v && v->t == Value::kNumber) ctrl.vendor = v->num;
  if (auto* v = props.get("ProductID"); v && v->t == Value::kNumber) ctrl.product = v->num;
  auto buttons = std::make_unique<CarButtonConn>();
  buttons->layout = layout;
  {
    shm::Hold hold(g_buttons->lock);
    const int32_t self = proc::self_pid();
    const bool same_owner_active =
        g_buttons->controls.source != 0 && g_buttons->controls.producer_pid == self;
    const bool active_touch =
        g_buttons->touches.source != 0 && g_buttons->touches.producer_pid == self &&
        g_buttons->display.uuid[0] != 0;
    const int active_touch_source = active_touch ? g_buttons->touches.source : 0;
    const bool newer_touch = active_touch && active_touch_source != g_buttons->controls_touch_source;
    if (!has_explicit_uuid && active_touch &&
        (!(same_owner_active && g_buttons->controls_display.uuid[0]) || newer_touch)) {
      memcpy(ctrl.uuid, g_buttons->display.uuid, sizeof ctrl.uuid);
    }
    const bool display_replaced =
        same_owner_active && (has_explicit_uuid || newer_touch) &&
        g_buttons->controls_display.uuid[0] != 0 && ctrl.uuid[0] != 0 &&
        strcmp(g_buttons->controls_display.uuid, ctrl.uuid) != 0;
    bool first_for_owner = false;
    buttons->owner_gen = g_buttons->controls.attach(self, &first_for_owner, display_replaced);
    if (first_for_owner || !g_buttons->controls.source ||
        (!g_buttons->controls_display.uuid[0] && ctrl.uuid[0])) {
      g_buttons->controls_display = ctrl;
      g_buttons->controls_touch_source = active_touch_source;
      g_buttons->controls.publish();
      shm::wake_all(&g_buttons->changed);
    } else if (newer_touch && ctrl.uuid[0] &&
               strcmp(g_buttons->controls_display.uuid, ctrl.uuid) == 0) {
      g_buttons->controls_touch_source = active_touch_source;
    }
  }
  cn.car_buttons = std::move(buttons);
  return 0;
}

void close_user_device(Connection& cn) {
  cn.home_button = false;
  if (cn.user_pointer_source) {
    const int src = cn.user_pointer_source;
    cn.user_pointer_source = 0;
    shm::Hold hold(g_buttons->lock);
    if (g_buttons->pointer_source == src) {
      g_buttons->pointer_source = 0;
      g_buttons->pointer_device = {};
      g_buttons->pointer_head = g_buttons->pointer_count = 0;
      shm::wake_all(&g_buttons->changed);
      g_buttons->pointer_producer_pid = 0;
    }
  }
  if (cn.car_buttons) {
    carplay::KeyEdge edges[32]{};
    size_t count = 0;
    carplay::release_all_buttons(cn.car_buttons->layout, cn.car_buttons->state, edges, count);
    const int gen = cn.car_buttons->owner_gen;
    cn.car_buttons.reset();
    shm::Hold hold(g_buttons->lock);
    if (g_buttons->controls.is_owner(gen)) {
      if (g_buttons->controls.refs > 1 && count > 0) {
        carplay::ControlEvent batch[32]{};
        for (size_t i = 0; i < count; ++i) {
          batch[i] = {gen, 0, edges[i].page, edges[i].usage, false, false, 0, 0, 0};
        }
        if (g_buttons->controls.push_batch(gen, batch, count, true)) {
          shm::wake_all(&g_buttons->changed);
        }
      }
      g_buttons->controls.detach(gen, [] {
        g_buttons->controls_display = {};
        g_buttons->controls_touch_source = 0;
        shm::wake_all(&g_buttons->changed);
      });
    }
  }
  if (!cn.car_touch) return;
  const int source = cn.car_touch->source;
  cn.car_touch.reset();
  shm::Hold hold(g_buttons->lock);
  g_buttons->touches.detach(source, [] {
    g_buttons->display = {};
    shm::wake_all(&g_buttons->changed);
  });
}

int32_t button_method(Connection& cn, uint32_t selector, const std::vector<uint64_t>& scalars,
                      const std::string& input) {
  switch (selector) {
    case 0: {
      constexpr uint8_t descriptor[] = {
        0x05, 0x0c, 0x09, 0x01, 0xa1, 0x01, 0x09, 0x40, 0x15, 0x00, 0x25, 0x01, 0x75,
        0x01, 0x95, 0x01, 0x81, 0x02, 0x75, 0x07, 0x95, 0x01, 0x81, 0x01, 0xc0,
      };
      Value props;
      if (!parse_matching(input, &props)) return kIOReturnBadArgument;
      const Value* d = props.get("ReportDescriptor");
      if (!d || d->t != Value::kData) return kIOReturnUnsupported;
      if (cn.car_touch || cn.car_buttons || cn.user_pointer_source) return kIOReturnExclusiveAccess;
      if (d->s.size() != sizeof descriptor || memcmp(d->s.data(), descriptor, sizeof descriptor)) {
        const Value* page = props.get("PrimaryUsagePage");
        const Value* usage = props.get("PrimaryUsage");
        if (g_user_pointer.node >= 0 && page && page->t == Value::kNumber && page->num == 1 &&
            usage && usage->t == Value::kNumber && usage->num == 2) {
          hostlink::DeviceInfo dev{};
          dev.flags = 1;
          if (const Value* p = props.get("Product"); p && p->t == Value::kString)
            snprintf(dev.name, sizeof dev.name, "%s", p->s.c_str());
          if (const Value* v = props.get("VendorID"); v && v->t == Value::kNumber) dev.vendor = v->num;
          if (const Value* v = props.get("ProductID"); v && v->t == Value::kNumber) dev.product = v->num;
          shm::Hold hold(g_buttons->lock);
          int src = ++g_buttons->pointer_next_source;
          if (src <= 0) src = g_buttons->pointer_next_source = 1;
          g_buttons->pointer_source = src;
          g_buttons->pointer_producer_pid = proc::self_pid();
          g_buttons->pointer_device = dev;
          g_buttons->pointer_head = g_buttons->pointer_count = 0;
          cn.user_pointer_source = src;
          shm::wake_all(&g_buttons->changed);
          return 0;
        }
        if (cn.home_button || scalars.size() > 1) return kIOReturnUnsupported;
        int32_t touch_ret = create_car_touch(cn, props, *d);
        int32_t final_ret = touch_ret != kIOReturnUnsupported ? touch_ret : create_car_buttons(cn, props, *d);
        if (!strcmp(g_exe_path, "/usr/libexec/airplayd")) {
          const char* kind = (touch_ret == 0) ? "touch" : (final_ret == 0 ? "controls" : "unsupported");
          ILOG(kMissing, "carplay hid create: kind=%s ret=%#x len=%zu slots=%u fields=%u",
               kind, final_ret, d->s.size(),
               (touch_ret == 0 && cn.car_touch) ? cn.car_touch->layout.slot_count : 0u,
               (touch_ret != 0 && final_ret == 0 && cn.car_buttons) ? cn.car_buttons->layout.field_count : 0u);
        }
        return final_ret;
      }
      cn.home_button = true;
      return 0;
    }
    case 1: close_user_device(cn); return 0;
    case 2:
      if (cn.user_pointer_source) {
        if (input.size() < 5) return kIOReturnBadArgument;
        const auto* bytes = reinterpret_cast<const uint8_t*>(input.data());
        const uint16_t rx = static_cast<uint16_t>(bytes[1] | (static_cast<uint16_t>(bytes[2]) << 8));
        const uint16_t ry = static_cast<uint16_t>(bytes[3] | (static_cast<uint16_t>(bytes[4]) << 8));
        const double x = static_cast<double>(rx) / 32767.0;
        const double y = static_cast<double>(ry) / 32767.0;
        shm::Hold hold(g_buttons->lock);
        if (g_buttons->pointer_source != cn.user_pointer_source) return kIOReturnNoDevice;
        const uint32_t cap = static_cast<uint32_t>(std::size(g_buttons->pointer_pending));
        if (g_buttons->pointer_count == cap) {
          g_buttons->pointer_head = (g_buttons->pointer_head + 1) % cap;
          --g_buttons->pointer_count;
        }
        const uint32_t tail = (g_buttons->pointer_head + g_buttons->pointer_count) % cap;
        g_buttons->pointer_pending[tail] = {now_ns(), x, y, static_cast<uint32_t>(bytes[0]),
                                            cn.user_pointer_source};
        ++g_buttons->pointer_count;
        shm::wake_all(&g_buttons->changed);
        return 0;
      }
      if (cn.car_touch) {
        carplay::TouchTracker next_tracker = cn.car_touch->tracker;
        carplay::TouchFrame frame{};
        if (scalars.size() != 1 ||
            !next_tracker.decode(cn.car_touch->layout, input, frame.finger, &frame.restart_mask))
          return kIOReturnBadArgument;
        frame.time_ns = now_ns();
        {
          shm::Hold hold(g_buttons->lock);
          if (!g_buttons->touches.push(cn.car_touch->source, frame)) return kIOReturnNoDevice;
          shm::wake_all(&g_buttons->changed);
        }
        cn.car_touch->tracker = next_tracker;
        return 0;
      }
      if (cn.car_buttons) {
        carplay::ButtonState next_state = cn.car_buttons->state;
        carplay::KeyEdge edges[32]{};
        size_t count = 0;
        carplay::ScrollDelta scroll{};
        if (scalars.size() != 1 ||
            !carplay::decode_button_report_ex(cn.car_buttons->layout, next_state, input,
                                              edges, count, &scroll))
          return kIOReturnBadArgument;
        carplay::ControlEvent batch[33]{};
        size_t n = 0;
        if (scroll.x || scroll.y || scroll.z) {
          batch[n++] = {cn.car_buttons->owner_gen, scalars[0], 0, 0, false, true,
                        static_cast<int16_t>(std::clamp(scroll.x, -32768, 32767)),
                        static_cast<int16_t>(std::clamp(scroll.y, -32768, 32767)),
                        static_cast<int16_t>(std::clamp(scroll.z, -32768, 32767))};
        }
        for (size_t i = 0; i < count; ++i) {
          batch[n++] = {cn.car_buttons->owner_gen, scalars[0], edges[i].page, edges[i].usage,
                        edges[i].down, false, 0, 0, 0};
        }
        {
          shm::Hold hold(g_buttons->lock);
          if (!g_buttons->controls.is_owner(cn.car_buttons->owner_gen)) return kIOReturnNoDevice;
          if (n > 0) {
            if (!g_buttons->controls.push_batch(cn.car_buttons->owner_gen, batch, n))
              return kIOReturnNoSpace;
            shm::wake_all(&g_buttons->changed);
          }
        }
        cn.car_buttons->state = next_state;
        return 0;
      }
      if (!cn.home_button) return kIOReturnNoDevice;
      if (input.size() != 1 || scalars.size() != 1) return kIOReturnBadArgument;
      return submit_button({scalars[0], (input[0] & 1) != 0});
    case 4: {
      if (cn.home_button) return 0;
      shm::Hold hold(g_buttons->lock);
      if (cn.user_pointer_source)
        return g_buttons->pointer_source == cn.user_pointer_source ? 0 : kIOReturnNoDevice;
      if (cn.car_buttons)
        return g_buttons->controls.is_owner(cn.car_buttons->owner_gen) ? 0 : kIOReturnNoDevice;
      return cn.car_touch && cn.car_touch->source == g_buttons->touches.source ? 0 : kIOReturnNoDevice;
    }
    default: return kIOReturnUnsupported;
  }
}

bool accepting(const std::string& cls) {
  return cls == "AppleMobileFileIntegrity" || cls == "IOKitDiagnostics" || cls == "AppleSEPManager" ||
         cls == "AppleKeyStore" || cls == "IOPMrootDomain" || cls == "IOMobileFramebufferShim" ||
         cls == "IOHIDSystem" || cls == "com_apple_filesystems_lifs";
}

uint64_t num_of(const Value& d, const char* key) {
  const Value* v = d.get(key);
  return v && v->t == Value::kNumber ? v->integer() : 0;
}

bool ext_pixels_of(const Value& d, const char* key, uint32_t* out) {
  const Value* v = d.get(key);
  if (!v || v->t != Value::kNumber) return true;
  if (v->is_float()) {
    double r = v->real();
    if (!(r >= 0.0) || r > static_cast<double>(INT32_MAX)) return false;
    *out = static_cast<uint32_t>(r);
    return true;
  }
  if (v->num > static_cast<uint64_t>(INT32_MAX)) return false;
  *out = static_cast<uint32_t>(v->num);
  return true;
}

bool extended_pixels(const Value& d, iosurface::Plane& plane) {
  return ext_pixels_of(d, "IOSurfacePlaneExtendedPixelsOnLeft", &plane.ext_left) &&
         ext_pixels_of(d, "IOSurfacePlaneExtendedPixelsOnRight", &plane.ext_right) &&
         ext_pixels_of(d, "IOSurfacePlaneExtendedPixelsOnTop", &plane.ext_top) &&
         ext_pixels_of(d, "IOSurfacePlaneExtendedPixelsOnBottom", &plane.ext_bottom);
}

bool surface_props(const std::string& ser, iosurface::Props* p) {
  Value d;
  if (!parse_matching(ser, &d, true) || d.t != Value::kDict) return false;
  *p = {};
  p->width = num_of(d, "IOSurfaceWidth");
  p->height = num_of(d, "IOSurfaceHeight");
  p->bytes_per_row = num_of(d, "IOSurfaceBytesPerRow");
  p->offset = num_of(d, "IOSurfaceOffset");
  p->alloc_size = num_of(d, "IOSurfaceAllocSize");
  p->pixel_format = static_cast<uint32_t>(num_of(d, "IOSurfacePixelFormat"));
  p->cache_mode = static_cast<uint32_t>(num_of(d, "IOSurfaceCacheMode"));
  p->bytes_per_element = static_cast<uint16_t>(num_of(d, "IOSurfaceBytesPerElement"));
  p->element_width = static_cast<uint8_t>(num_of(d, "IOSurfaceElementWidth"));
  p->element_height = static_cast<uint8_t>(num_of(d, "IOSurfaceElementHeight"));
  if (const Value* planes = d.get("IOSurfacePlaneInfo"); planes && planes->t == Value::kArray) {
    for (const Value& pl : planes->arr) {
      if (p->plane_count >= 4 || pl.t != Value::kDict) break;
      iosurface::Plane& o = p->planes[p->plane_count++];
      o.width = num_of(pl, "IOSurfacePlaneWidth");
      o.height = num_of(pl, "IOSurfacePlaneHeight");
      if (const Value* bv = pl.get("IOSurfacePlaneBase"); bv && bv->t == Value::kNumber) {
        o.base = bv->integer();
        o.has_base = true;
      }
      if (const Value* ov = pl.get("IOSurfacePlaneOffset"); ov && ov->t == Value::kNumber) {
        o.offset = ov->integer();
        o.has_offset = true;
      }
      o.bytes_per_row = num_of(pl, "IOSurfacePlaneBytesPerRow");
      o.size = num_of(pl, "IOSurfacePlaneSize");
      o.bytes_per_element = static_cast<uint16_t>(num_of(pl, "IOSurfacePlaneBytesPerElement"));
      o.element_width = static_cast<uint8_t>(num_of(pl, "IOSurfacePlaneElementWidth"));
      o.element_height = static_cast<uint8_t>(num_of(pl, "IOSurfacePlaneElementHeight"));
      if (!extended_pixels(pl, o)) return false;
    }
  }
  return p->plane_count || extended_pixels(d, p->planes[0]);
}

}

void release_process(int32_t pid) {
  if (g_acm && pid > 0) {
    shm::Hold hold(g_acm->lock);
    g_acm->contexts.release(pid);
  }
  if (!g_buttons || pid <= 0) return;
  shm::Hold hold(g_buttons->lock);
  g_buttons->touches.release_process(pid, [] {
    g_buttons->display = {};
    shm::wake_all(&g_buttons->changed);
  });
  g_buttons->controls.release_process(pid, [] {
    g_buttons->controls_display = {};
    g_buttons->controls_touch_source = 0;
    shm::wake_all(&g_buttons->changed);
  });
  if (g_buttons->pointer_producer_pid == pid) {
    g_buttons->pointer_source = 0;
    g_buttons->pointer_device = {};
    g_buttons->pointer_head = g_buttons->pointer_count = 0;
    shm::wake_all(&g_buttons->changed);
    g_buttons->pointer_producer_pid = 0;
  }
}

void init_input() {
  g_buttons = shm::make<ButtonReports>();
  g_inputs = shm::make<InputRegistry>();
  g_gpu_busy = shm::make<GpuBusyCache>();
  for (auto& settings : g_inputs->settings) settings = {};
  std::copy_n(hostlink::boot_mice, hostlink::kMice, g_inputs->mice);
  std::copy_n(hostlink::boot_gamepads, hostlink::kGamepads, g_inputs->gamepads);
  std::copy_n(hostlink::boot_keyboards, hostlink::kKeyboards, g_inputs->keyboards);
}

bool has_dynamic_island() {
  if (g_dynamic_island) return true;
  load();
  return g_native_island;
}

uint64_t sample_gpu_utilization(GpuBusyState& state, uint64_t now_ns, bool allow_sample,
                                bool (*read_sample)(char* buf, size_t size, void* ctx),
                                void* ctx) {
  static constexpr uint64_t kMinSampleIntervalNs = 200'000'000ULL;
  if (!allow_sample) return cached_gpu_utilization(state, now_ns);
  if (state.has_sample && now_ns >= state.last_ns &&
      now_ns - state.last_ns < kMinSampleIntervalNs) {
    return cached_gpu_utilization(state, now_ns);
  }
  char buf[64] = {};
  if (read_sample && read_sample(buf, sizeof(buf), ctx)) {
    unsigned long long busy = 0, total = 0;
    if (sscanf(buf, "%llu %llu", &busy, &total) == 2 && total > 0) {
      uint64_t util = static_cast<uint64_t>((busy * 100ULL + total / 2ULL) / total);
      if (util > 100) util = 100;
      state.last_util = util;
      state.last_valid_ns = now_ns;
      state.has_valid = 1;
    }
  }
  state.last_ns = now_ns;
  state.has_sample = 1;
  return cached_gpu_utilization(state, now_ns);
}

bool disk_node(const char* name, bool* raw, uint32_t* rdev) {
  *raw = name[0] == 'r';
  if (*raw) ++name;
  if (strncmp(name, "disk", 4) != 0) return false;
  load();
  for (const Node& n : g_nodes) {
    const Value* bsd = n.props.get("BSD Name");
    const Value* major = n.props.get("BSD Major");
    const Value* minor = n.props.get("BSD Minor");
    if (!bsd || bsd->s != name || !major || !minor) continue;
    *rdev = static_cast<uint32_t>(major->num << 24 | minor->num);
    return true;
  }
  return false;
}

const char* boot_volume_uuid() {
  load();
  for (const Node& n : g_nodes) {
    if (n.cls != "AppleAPFSVolume" || n.name != "Macintosh HD") continue;
    const Value* uuid = n.props.get("UUID");
    if (uuid && uuid->t == Value::kString) return uuid->s.c_str();
  }
  return nullptr;
}

bool apfs_volume(const char* bsd, std::string* name, std::string* uuid) {
  load();
  for (const Node& n : g_nodes) {
    if (n.cls != "AppleAPFSVolume") continue;
    const Value* b = n.props.get("BSD Name");
    if (!b || b->t != Value::kString || b->s != bsd) continue;
    const Value* u = n.props.get("UUID");
    std::string storage;
    if (name) *name = effective_name(n, storage);
    if (uuid) *uuid = u && u->t == Value::kString ? u->s : "";
    return true;
  }
  return false;
}

uint64_t user_client_trap(const uint64_t* a) {
  load();
  uint64_t data = 0;
  const Connection* conn = ipc::kobject_of(static_cast<uint32_t>(a[0]), &data) == Kobj::kIoConnect ? g_conns.at(data) : nullptr;
  if (!conn) return static_cast<uint32_t>(kIOReturnBadArgument);
  const std::string& cls = g_nodes[conn->node].cls;
  if (cls == "IOSurfaceRoot") return iosurface::trap(static_cast<uint32_t>(a[1]), a + 2);
  if (g_nodes[conn->node].socket.empty() && conforms(g_nodes[conn->node], gpu::kServiceClass)) {
    const int32_t r = gpu::trap(conn->type, static_cast<uint32_t>(a[1]), a + 2);
    if (r != kIOReturnUnsupported) return static_cast<uint32_t>(r);
  }
  ILOG(kMissing, "IOConnectTrap %s index %llu", cls.c_str(), (unsigned long long)a[1]);
  return static_cast<uint32_t>(kIOReturnUnsupported);
}

bool serve(Kobj kind, const Request& rq, ReplySpec& out) {
  load();
  Reader rd(rq);
  int node = kind == Kobj::kIoObject ? static_cast<int>(rq.kobj_data) : -1;
  const uint32_t object_generation = rq.kobj_data >> 32;
  if (node >= static_cast<int>(g_nodes.size())) node = -1;
  Connection* const conn = kind == Kobj::kIoConnect ? g_conns.at(rq.kobj_data) : nullptr;
  std::unique_lock<std::mutex> user_device;
  if (conn && g_nodes[conn->node].cls == "IOHIDResource")
    user_device = std::unique_lock(g_user_device_lock);
  Iterator* const iter = kind == Kobj::kIoIterator ? g_iters.at(rq.kobj_data) : nullptr;
  auto need_node = [&]() {
    if (node < 0) { out.ret = kIOReturnBadArgument; return false; }
    return true;
  };
  switch (rq.id) {
    case 2877: {
      out.u64(0x0000000013480000ull);
      return true;
    }
    case 2800: {
      if (kind == Kobj::kIoIterator) { out.cstr("IOUserIterator", 15); return true; }
      if (kind == Kobj::kIoConnect) { out.cstr("IOUserClient", 13); return true; }
      if (!need_node()) return true;
      const std::string& c = g_nodes[node].cls;
      out.cstr(c.c_str(), c.size() + 1);
      return true;
    }
    case 2801: {
      std::string cls = rd.cstr();
      out.u32(node >= 0 && conforms(g_nodes[node], cls) ? 1 : 0);
      return true;
    }
    case 2860: {
      std::string cls = rd.cstr();
      std::string sup;
      for (const auto& nd : g_nodes)
        for (size_t k = 0; k + 1 < nd.chain.size(); ++k)
          if (nd.chain[k] == cls) { sup = nd.chain[k + 1]; break; }
      if (sup.empty()) { out.ret = kIOReturnNotFound; return true; }
      out.cstr(sup.c_str(), sup.size() + 1);
      return true;
    }
    case 2802: {
      std::lock_guard<std::mutex> hold(g_iter_lock);
      uint32_t port = 0;
      if (iter) {
        Iterator& it = *iter;
        if (it.pos < it.items.size()) port = ipc::io_object_port(it.items[it.pos++]);
        else if (it.live) {
          it.items.clear();
          it.pos = 0;
        }
      }
      out.ports.push_back(port);
      return true;
    }
    case 2803: {
      std::lock_guard<std::mutex> hold(g_iter_lock);
      if (iter) iter->pos = 0;
      return true;
    }
    case 2834:
      out.u32(1);
      return true;
    case 2844: case 2882: {
      if (!need_node()) return true;
      std::string ms = rq.id == 2844 ? rd.cstr() : rd.inband();
      Value m;
      if (!parse_matching(ms, &m)) { out.ret = kIOReturnBadArgument; return true; }
      out.u32(current_input(g_nodes[node], object_generation) && matches(node, m) ? 1 : 0);
      return true;
    }
    case 2873: case 2804: case 2880: case 2881: {
      std::string ms = (rq.id == 2873 || rq.id == 2804) ? rd.cstr() : rd.inband();
      Value m;
      if (!parse_matching(ms, &m)) { out.ret = kIOReturnBadArgument; return true; }
      std::vector<uint64_t> found = match_all(m);
      ILOG(kMissing, "IOKit match %s -> %zu", describe(m).c_str(), found.size());
      if (rq.id == 2873 || rq.id == 2880) out.ports.push_back(found.empty() ? 0 : ipc::io_object_port(found[0]));
      else out.ports.push_back(ipc::kobject_port(Kobj::kIoIterator, g_iters.add(std::move(found))));
      return true;
    }
    case 2883: case 2884: case 2849: case 2868: {
      std::string type = rd.cstr();
      std::string ms = (rq.id == 2849 || rq.id == 2868) ? rd.cstr() : rd.inband();
      Value m;
      NotificationHeader header{};
      if (type == "IOServiceFirstPublish" || type == "IOServicePublish") header.type = 100;
      if (type == "IOServiceFirstMatch" || type == "IOServiceMatched") header.type = 101;
      if (type == "IOServiceTerminate") header.type = 102;
      if (!header.type || !parse_matching(ms, &m)) {
        out.ports.push_back(iterator_port({}));
        return true;
      }
      std::lock_guard<std::mutex> hold(g_iter_lock);
      std::vector<uint64_t> found;
      if (header.type != 102) found = match_all(m);
      ILOG(kMissing, "IOKit notification %s %s -> %zu", type.c_str(), describe(m).c_str(), found.size());
      size_t index = g_iters.add(std::move(found));
      const Value* provider = m.get("IOProviderClass");
      int hid = g_keyboards[0].node >= 0 ? g_keyboards[0].node :
                g_mice[0].node >= 0 ? g_mice[0].node : g_gamepads[0].node;
      if (hid >= 0 && (!provider || conforms(g_nodes[hid], provider->s)) &&
          rq.nports == 1 && rd.references(header.refs, rq.id == 2884 || rq.id == 2868)) {
        out.reply_notifier = ipc::io_matching_create(rq.ports[0], index);
        if (out.reply_notifier) {
          g_iters.at(index)->live = true;
          g_matching.push_back({out.reply_notifier, index, header, std::move(m)});
        }
      }
      out.ports.push_back(out.reply_notifier ? 0 : ipc::kobject_port(Kobj::kIoIterator, index));
      return true;
    }
    case 2850: case 2869: {
      std::string type;
      uint64_t refs[8] = {};
      if (rq.nports != 1 || !rd.interest(type, refs, rq.id == 2869)) {
        out.ret = kIOReturnBadArgument;
        return true;
      }
      if (node >= 0 && g_nodes[node].hotplug() && type == "IOGeneralInterest") {
        std::lock_guard<std::mutex> hold(g_iter_lock);
        if (!current_input(g_nodes[node], rq.kobj_data >> 32)) { out.ret = kIOReturnNoDevice; return true; }
        out.reply_notifier = ipc::io_interest_create(rq.ports[0], rq.kobj_data);
        if (!out.reply_notifier) { out.ret = kIOReturnBadArgument; return true; }
        Interest c{out.reply_notifier, node, {12, 160, {}}};
        memcpy(c.header.refs, refs, sizeof refs);
        g_interest.push_back(c);
        out.ports.push_back(0);
        return true;
      }
      if (node >= 0 && node == g_battery && type == "IOGeneralInterest") {
        battery::Report rep{};
        int64_t fc = 0;
        if (battery::enabled() || battery::current(&rep, &fc)) {
          uint64_t notifier = battery::add_interest(rq.ports[0], refs, static_cast<uint64_t>(node));
          if (!notifier) {
            out.ret = kIOReturnBadArgument;
            return true;
          }
          out.ports.push_back(0);
          out.reply_notifier = notifier;
          return true;
        }
      }
      out.ports.push_back(iterator_port({}));
      return true;
    }
    case 2809: {
      std::string p = rd.cstr();
      int i = from_path(p);
      ILOG(kMissing, "IOKit path %s -> %d", p.c_str(), i);
      out.ports.push_back(object_port(i));
      return true;
    }
    case 2827:
      out.ports.push_back(object_port(0));
      return true;
    case 2887: {
      std::string nm = rd.cstr();
      bool any = false;
      for (const auto& nd : g_nodes)
        if ((nd.planes & 2) && nd.name == nm) any = true;
      out.u32(any);
      return true;
    }
    case 2810: case 2843: {
      if (!need_node()) return true;
      std::string storage;
      const auto& nm = effective_name(g_nodes[node], storage);
      out.cstr(nm.c_str(), nm.size() + 1);
      return true;
    }
    case 2854: {
      if (!need_node()) return true;
      std::string plane = rd.cstr();
      int parent = g_nodes[node].parent;
      if (parent < 0) { out.ret = kIOReturnNotFound; return true; }
      std::vector<int> sib = children_in(parent, plane_bit(plane));
      size_t k = 0;
      while (k < sib.size() && sib[k] != node) ++k;
      char loc[16];
      snprintf(loc, sizeof loc, "%zu", k + 1);
      out.cstr(loc, strlen(loc) + 1);
      return true;
    }
    case 2826: {
      if (!need_node()) return true;
      std::string p = path_of(node, rd.cstr());
      out.cstr(p.c_str(), p.size() + 1);
      return true;
    }
    case 2829: {
      std::string plane = rd.cstr();
      out.u32(node >= 0 && (g_nodes[node].planes & plane_bit(plane)) ? 1 : 0);
      return true;
    }
    case 2871:
      out.u64(node >= 0 ? registry_id(rq.kobj_data) : 0);
      return true;
    case 2813: case 2814: case 2833: case 2806: {
      std::string plane = rd.cstr();
      int bit = plane_bit(plane);
      std::vector<int> items;
      if (rq.id == 2813 && node >= 0) items = children_in(node, bit);
      if (rq.id == 2814 && node >= 0 && g_nodes[node].parent >= 0) items.push_back(g_nodes[node].parent);
      if (rq.id == 2833 || rq.id == 2806) {
        uint32_t options = rd.u32();
        int start = rq.id == 2806 ? (bit == 2 ? g_dt_root : 0) : node;
        if (start >= 0) {
          if (options & 2) {
            for (int p = g_nodes[start].parent; p >= 0; p = g_nodes[p].parent) {
              if (g_nodes[p].planes & bit) items.push_back(p);
              if (!(options & 1)) break;
            }
          } else {
            std::vector<int> stack = children_in(start, bit);
            while (!stack.empty()) {
              int c = stack.front();
              stack.erase(stack.begin());
              items.push_back(c);
              if (options & 1)
                for (int k : children_in(c, bit)) stack.push_back(k);
            }
          }
        }
      }
      out.ports.push_back(iterator_port(items));
      return true;
    }
    case 2812: {
      if (!need_node()) return true;
      std::string nm = rd.cstr();
      uint32_t cap = rd.u32();
      Value snapshot;
      const Value* v = node_properties(node, snapshot, &object_generation,
                                       nm == "PerformanceStatistics")
                           .get(nm.c_str());
      if (!v) { out.ret = kIOReturnNoResources; return true; }
      std::string bytes;
      if (!prop_bytes(*v, &bytes)) { out.ret = kIOReturnBadArgument; return true; }
      if (bytes.size() > cap) { out.ret = kIOReturnIPCError; return true; }
      out.inband(bytes.data(), static_cast<uint32_t>(bytes.size()));
      return true;
    }
    case 2805: case 2879: case 2889: case 2855: {
      if (!need_node()) return true;
      std::string plane, nm;
      uint32_t options = 0;
      if (rq.id == 2805) {
        nm = rd.cstr();
      } else {
        plane = rd.cstr();
        nm = rd.cstr();
        options = rd.u32();
      }
      Value snapshot;
      const Value* v = node_properties(node, snapshot, &object_generation,
                                       nm == "PerformanceStatistics")
                           .get(nm.c_str());
      Value keys;
      if (nm == "IORegistryEntryPropertyKeys") {
        keys.t = Value::kArray;
        for (const auto& property : node_properties(node, snapshot, &object_generation).dict) {
          Value name;
          name.t = Value::kString;
          name.s = property.first;
          keys.arr.push_back(std::move(name));
        }
        v = &keys;
      }
      if (options & 2) {
        for (int c = g_nodes[node].parent; c >= 0 && !v; c = g_nodes[c].parent)
          v = node_properties(c, snapshot, nullptr, nm == "PerformanceStatistics").get(nm.c_str());
      } else if (options & 1) {
        const int bit = registered_plane_bit(plane);
        if (!v && bit && (g_nodes[node].planes & bit)) {
          std::vector<uint8_t> visited(g_nodes.size(), 0);
          std::deque<int> q;
          q.push_back(node);
          visited[static_cast<size_t>(node)] = 1;
          while (!q.empty() && !v) {
            int c = q.front();
            q.pop_front();
            for (int ch : children_in(c, bit)) {
              if (visited[static_cast<size_t>(ch)]) continue;
              visited[static_cast<size_t>(ch)] = 1;
              v = node_properties(ch, snapshot, nullptr, nm == "PerformanceStatistics")
                      .get(nm.c_str());
              if (v) break;
              q.push_back(ch);
            }
          }
        }
      }
      if (log_on(Log::kMissing) &&
          (log_on(Log::kTrap) || !said_before(std::hash<std::string>()(nm) * 31 + static_cast<uint64_t>(node))))
        logf("IOKit property %s of %s: %s", nm.c_str(), g_nodes[node].name.c_str(), v ? "found" : "not found");
      if (!v) { out.ret = kIOReturnNotFound; return true; }
      std::vector<uint8_t> bytes;
      if (rq.id == 2805 || rq.id == 2855) {
        std::string x;
        xml(x, *v);
        bytes.assign(x.begin(), x.end());
        bytes.push_back(0);
      } else {
        bytes = serialize(*v);
      }
      if (rq.id == 2889) {
        uint64_t buf = rd.u64(), bufsize = rd.u64();
        if (buf && bufsize >= bytes.size()) {
          if (!vm::range_in_guest(buf, bytes.size()) ||
              (!bytes.empty() && !trap::copy_out(buf, bytes.data(), bytes.size()))) {
            out.ret = kIOReturnBadArgument;
            return true;
          }
          ool_reply(out, {});
          out.u64(bytes.size());
          out.u32(0);
          return true;
        }
        ool_reply(out, bytes);
        out.u64(0);
        out.u32(static_cast<uint32_t>(bytes.size()));
        return true;
      }
      ool_reply(out, bytes);
      out.u32(static_cast<uint32_t>(bytes.size()));
      return true;
    }
    case 2811: case 2878: case 2888: {
      if (!need_node()) return true;
      Value snapshot;
      Value all = node_properties(node, snapshot, &object_generation);
      if (all.t != Value::kDict) all.t = Value::kDict;
      std::vector<uint8_t> bytes;
      if (rq.id == 2811) {
        std::string x;
        xml(x, all);
        bytes.assign(x.begin(), x.end());
        bytes.push_back(0);
      } else {
        bytes = serialize(all);
      }
      if (rq.id == 2888) {
        uint64_t buf = rd.u64(), bufsize = rd.u64();
        if (buf && bufsize >= bytes.size()) {
          if (!vm::range_in_guest(buf, bytes.size()) ||
              (!bytes.empty() && !trap::copy_out(buf, bytes.data(), bytes.size()))) {
            out.ret = kIOReturnBadArgument;
            return true;
          }
          ool_reply(out, {});
          out.u64(bytes.size());
          out.u32(0);
          return true;
        }
        ool_reply(out, bytes);
        out.u64(0);
        out.u32(static_cast<uint32_t>(bytes.size()));
        return true;
      }
      ool_reply(out, bytes);
      out.u32(static_cast<uint32_t>(bytes.size()));
      return true;
    }
    case 2863: {
      if (!conn) {
        out.ret = kIOReturnUnsupported;
        return true;
      }
      Connection& c = *conn;
      const Node& n = g_nodes[c.node];
      uint32_t mtype = rd.u32();
      if (c.type == kHidFastPathClientType) {
        if (mtype != 0) { out.ret = kIOReturnUnsupported; return true; }
        if (!c.fast_path) {
          uint64_t addr = 0;
          if (vm::map_anon(&addr, kFastPathBytes, 0, 1 , PROT_READ | PROT_WRITE) != 0) {
            out.ret = kIOReturnNoMemory;
            return true;
          }
          c.fast_path = reinterpret_cast<uint32_t*>(addr);
        }
        out.u64(reinterpret_cast<uint64_t>(c.fast_path));
        out.u64(kFastPathBytes);
        return true;
      }
      if (conforms(n, "IOHIDSystem")) {
        static uint64_t g_hid_sys_mem = 0;
        constexpr uint64_t kHidSysBytes = 64 * 1024;
        if (!g_hid_sys_mem) {
          if (vm::map_anon(&g_hid_sys_mem, kHidSysBytes, 0, 1 , PROT_READ | PROT_WRITE) != 0) {
            out.ret = kIOReturnNoMemory;
            return true;
          }
        }
        out.u64(g_hid_sys_mem);
        out.u64(kHidSysBytes);
        return true;
      }
      if (n.cls == "IOMobileFramebufferShim" && mtype == kFrameInfoType) {
        std::lock_guard<std::mutex> hold(g_frame_info.lock);
        if (!frame_info_told()) {
          out.ret = kIOReturnUnsupported;
          return true;
        }
        if (!g_frame_info.queue) {
          uint64_t addr = 0;
          if (vm::map_anon(&addr, kFrameInfoQueueBytes, 0, 1 , PROT_READ | PROT_WRITE) != 0) {
            out.ret = kIOReturnNoMemory;
            return true;
          }
          g_frame_info.queue = reinterpret_cast<uint32_t*>(addr);
          g_frame_info.queue[0] = kFrameInfoQueueSize;
        }
        out.u64(reinterpret_cast<uint64_t>(g_frame_info.queue));
        out.u64(kFrameInfoQueueBytes);
        return true;
      }
      if (mtype != 0) {
        out.ret = kIOReturnUnsupported;
        return true;
      }
      if (c.home_button || c.car_touch || c.car_buttons) {
        if (!c.report_queue) {
          if (vm::map_anon(&c.report_queue, kHidQueueBytes, 0, 1, PROT_READ | PROT_WRITE) != 0) {
            out.ret = kIOReturnNoMemory;
            return true;
          }
          *reinterpret_cast<uint32_t*>(c.report_queue) = kHidQueueSize;
        }
        out.u64(c.report_queue);
        out.u64(kHidQueueBytes);
        return true;
      }
      if (!conforms(n, "IOHIDEventService")) {
        out.ret = kIOReturnUnsupported;
        return true;
      }
      std::lock_guard<std::mutex> hold(g_hid_lock);
      if (!current_input(n, c.generation)) {
        out.ret = kIOReturnNoDevice;
        return true;
      }
      HidService* h = hid_service(c.node);
      if (n.hotplug() && h->owner != UINT64_MAX && h->owner != rq.kobj_data) {
        out.ret = kIOReturnExclusiveAccess;
        return true;
      }
      if (!h->queue) {
        uint64_t addr = 0;
        if (vm::map_anon(&addr, kHidQueueBytes, 0, 1 , PROT_READ | PROT_WRITE) != 0) {
          out.ret = kIOReturnNoMemory;
          return true;
        }
        h->queue = reinterpret_cast<uint32_t*>(addr);
        h->queue[0] = kHidQueueSize;
        open_input(*h);
      }
      if (n.hotplug()) {
        h->owner = rq.kobj_data;
        c.report_queue = reinterpret_cast<uint64_t>(h->queue);
      }
      out.u64(reinterpret_cast<uint64_t>(h->queue));
      out.u64(kHidQueueBytes);
      return true;
    }
    case 2864:
      if (conn) release_fast_path(*conn);
      return true;
    case 2818: case 2867:
      if (conn && conforms(g_nodes[conn->node], "IOHIDEventService")) {
        std::lock_guard<std::mutex> hold(g_hid_lock);
        int index = conn->node;
        HidService& d = *hid_service(index);
        const auto& cn = *conn;
        if (!current_input(g_nodes[index], cn.generation)) { out.ret = kIOReturnNoDevice; return true; }
        if (g_nodes[index].hotplug()) {
          if (d.owner != UINT64_MAX && d.owner != rq.kobj_data) {
            out.ret = kIOReturnExclusiveAccess;
            return true;
          }
          if (rq.nports && rq.ports[0]) d.owner = rq.kobj_data;
        }
        bool opening = !d.notify_port;
        d.notify_port = rq.nports ? rq.ports[0] : 0;
        if (opening) open_input(d);
      } else if (conn && g_nodes[conn->node].cls == "IOMobileFramebufferShim" && rd.u32() == kFrameInfoType) {
        std::lock_guard<std::mutex> hold(g_frame_info.lock);
        g_frame_info.notify_port = rq.nports ? rq.ports[0] : 0;
      }
      return true;
    case 2828: case 2821: case 2816: case 2832: case 2890: case 2851:
      if (rq.id == 2816 && conn && g_nodes[conn->node].cls == "IOHIDResource") {
        if (conn->report_queue) vm::deallocate(conn->report_queue, kHidQueueBytes);
        conn->report_queue = 0;
        close_user_device(*conn);
      }
      if (rq.id == 2816 && conn) {
        auto& cn = *conn;
        if (g_nodes[cn.node].hotplug()) {
          std::lock_guard<std::mutex> hold(g_hid_lock);
          HidService& d = *hid_service(cn.node);
          if (d.owner == rq.kobj_data) {
            d.owner = UINT64_MAX;
            d.queue = nullptr;
            d.notify_port = 0;
          }
          if (cn.report_queue) vm::deallocate(cn.report_queue, kHidQueueBytes);
          cn.report_queue = 0;
        }
        if (conforms(g_nodes[conn->node], gpu::kServiceClass)) gpu::close(conn->type);
        release_fast_path(*conn);
        if (!g_nodes[conn->node].socket.empty()) {
          std::lock_guard<std::mutex> hold(package_lock(rq.kobj_data));
          close_package(*conn);
        }
      }
      if (rq.id == 2828 || rq.id == 2821) {
        const int n = rq.id == 2828 ? node : conn ? conn->node : -1;
        if (n >= 0 && (g_nodes[n].cls == "AppleARMBacklight" ||
                       conforms(g_nodes[n], "IOHIDEventService") ||
                       conforms(g_nodes[n], "IOHIDSystem"))) {
          uint32_t generation = rq.id == 2828 ? rq.kobj_data >> 32 : conn->generation;
          service_properties(n, generation, rq);
        }
        out.u32(0);
      }
      return true;
    case 2831:
      out.u32(0);
      return true;
    case 2856:
      out.u64(0);
      out.u32(0);
      out.u64(0);
      return true;
    case 2862: {
      if (!need_node()) return true;
      uint32_t type = rd.u32();
      ILOG(kMissing, "IOServiceOpen %s type %u", g_nodes[node].cls.c_str(), type);
      if (conforms(g_nodes[node], gpu::kServiceClass) && type == gpu::kEventClient) {
        const uint64_t name = gpu::event_port_open();
        if (!name) { out.ret = kIOReturnUnsupported; return true; }
        out.ports.push_back(ipc::kobject_port(Kobj::kIoConnect, gpu::kEventPortTag | name));
        out.u32(0);
        return true;
      }
      if (conforms(g_nodes[node], gpu::kServiceClass)) {
        if (int32_t r = gpu::open(type)) { out.ret = r; return true; }
      }
      uint32_t generation = rq.kobj_data >> 32;
      if (!current_input(g_nodes[node], generation)) {
        out.ret = kIOReturnNoDevice;
        return true;
      }
      if (conforms(g_nodes[node], "IO80211Controller") || conforms(g_nodes[node], "IO80211Interface")) {
        out.ret = kIOReturnUnsupported;
        return true;
      }
      int package_fd = -1;
      if (!g_nodes[node].socket.empty()) {
        int32_t result = 0;
        package_fd = iokit_package::open(g_nodes[node].socket.c_str(), g_nodes[node].cls,
                                         static_cast<uint32_t>(proc::self_pid()), type, &result);
        if (package_fd < 0) {
          ILOG(kMissing, "IOServiceOpen %s: its package's daemon answers %#x", g_nodes[node].cls.c_str(), result);
          out.ret = result;
          return true;
        }
      }
      const uint64_t opened = g_conns.add(node, type, generation);
      g_conns.at(opened)->package_fd = package_fd;
      if (conforms(g_nodes[node], "IOHIDEventService") && type == kHidFastPathClientType) {
        const MotionSensor* m = motion_sensor_of(node);
        if (!m || (m->sensor != hostlink::kDeviceMotion && m->sensor != hostlink::kCompassMotion)) {
          out.ret = kIOReturnUnsupported;
          return true;
        }
      } else if (conforms(g_nodes[node], "IOHIDEventService")) {
        if (type != kHidEventServiceClientType) { out.ret = kIOReturnUnsupported; return true; }
        std::lock_guard<std::mutex> hold(g_hid_lock);
        HidService* h = hid_service(node);
        if (h->usage_page == kUsagePageConsumer && g_button_reader != getpid()) {
          pthread_t reader;
          if (create_host_thread(&reader, nullptr, deliver_buttons, nullptr) == 0) {
            pthread_detach(reader);
            g_button_reader = getpid();
          }
        }
        hostlink::set_input_sink(input_from_host);
        hostlink::start();
      }
      out.ports.push_back(ipc::kobject_port(Kobj::kIoConnect, opened));
      out.u32(0);
      return true;
    }
    case 2820: {
      uint64_t data = 0;
      const bool ours = conn && conn->type == gpu::kBundleClient &&
                        conforms(g_nodes[conn->node], gpu::kServiceClass);
      if (!ours || !rq.nports || ipc::kobject_of(rq.ports[0], &data) != Kobj::kIoConnect ||
          !(data & gpu::kEventPortTag))
        out.ret = kIOReturnBadArgument;
      return true;
    }
    case 2817: {
      if (conn) {
        const auto& c = *conn;
        out.ports.push_back(ipc::io_object_port(uint64_t(c.generation) << 32 | c.node));
      } else out.ret = kIOReturnBadArgument;
      return true;
    }
    case 2872: {
      if (!conn) { out.ret = kIOReturnBadArgument; return true; }
      const uint32_t selector = rd.u32();
      std::vector<uint64_t> scalars(std::min(rd.u32(), 16u));
      rd.scalars(scalars);
      const Node& n = g_nodes[conn->node];
      if (is_apple_tv() && n.cls == "IOAVVideoInterface" && selector == 13) {
        const Value* attrs = nullptr;
        for (const auto& fn : g_nodes) {
          if (fn.cls == "IOMobileFramebufferShim") {
            attrs = fn.props.get("DisplayAttributes");
            if (attrs) break;
          }
        }
        if (!attrs) { out.ret = kIOReturnNotFound; return true; }
        std::string x;
        xml(x, *attrs);
        std::vector<uint8_t> bytes(x.begin(), x.end());
        bytes.push_back(0);
        ool_reply(out, bytes);
        out.inband(nullptr, 0);
        out.u32(0);
        out.u32(static_cast<uint32_t>(g_ool.size()));
        return true;
      }
      if (is_apple_tv() && n.cls == "IOAVService" && selector == 26) {
        const uint32_t ew = kPanelWidth;
        const uint32_t eh = kPanelHeight;
        const uint32_t ehz = hostlink::g_refresh_hz > 0 ? static_cast<uint32_t>(hostlink::g_refresh_hz) : 60u;
        uint32_t hblank = 80u, hfp = 16u, hsync = 32u;
        uint32_t vblank = 60u, vfp = 8u, vsync = 4u;
        uint64_t pclk_10khz = 0;
        if (ew == 3840 && eh == 2160 && ehz == 60) {
          hblank = 560u; hfp = 176u; hsync = 88u;
          vblank = 90u; vfp = 8u; vsync = 10u;
          pclk_10khz = 59400u;
        } else if (ew == 3840 && eh == 2160 && ehz == 120) {
          hblank = 560u; hfp = 176u; hsync = 88u;
          vblank = 90u; vfp = 8u; vsync = 10u;
          pclk_10khz = 118800u;
        } else if (ew == 3840 && eh == 2160 && ehz == 100) {
          hblank = 1440u; hfp = 1056u; hsync = 88u;
          vblank = 90u; vfp = 8u; vsync = 10u;
          pclk_10khz = 118800u;
        } else {
          pclk_10khz = (static_cast<uint64_t>(ew + hblank) * (eh + vblank) * ehz + 5000u) / 10000u;
        }
        const bool fits_legacy_dtd = ew >= 1u && ew <= 4095u && eh >= 1u && eh <= 4095u &&
                                     hblank <= 4095u && vblank <= 4095u &&
                                     pclk_10khz >= 1u && pclk_10khz <= 65535u;
        std::vector<uint8_t> edid(fits_legacy_dtd ? 256 : 384, 0);
        static const uint8_t kHdr[8] = {0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
        memcpy(edid.data(), kHdr, 8);
        edid[8] = 0x06; edid[9] = 0x10;
        edid[10] = 0x50; edid[11] = 0xA0;
        edid[12] = 0x01;
        edid[16] = 1; edid[17] = 36;
        edid[18] = 1; edid[19] = 4;
        edid[20] = 0xB2;
        edid[21] = 160; edid[22] = 90;
        edid[23] = 120;
        edid[24] = fits_legacy_dtd ? 0x0A : 0x08;
        static const uint8_t kChroma[10] = {0xEE, 0x91, 0xA3, 0x54, 0x4C, 0x99, 0x26, 0x0F, 0x50, 0x54};
        memcpy(edid.data() + 25, kChroma, 10);
        memset(edid.data() + 38, 0x01, 16);
        static const uint8_t kName[18] = {
            0x00, 0x00, 0x00, 0xFC, 0x00, 'V', 'i', 'r', 't', 'u', 'a', 'l', ' ', 'T', 'V', '\n', ' ', ' '};
        if (fits_legacy_dtd) {
          if (ew == 3840 && eh == 2160 && ehz == 60) {
            static const uint8_t kDtd4k60[18] = {
                0x08, 0xE8, 0x00, 0x30, 0xF2, 0x70, 0x5A, 0x80, 0xB0,
                0x58, 0x8A, 0x00, 0x40, 0x84, 0x63, 0x00, 0x00, 0x1E};
            memcpy(edid.data() + 54, kDtd4k60, 18);
          } else {
            uint8_t* dtd = edid.data() + 54;
            dtd[0] = static_cast<uint8_t>(pclk_10khz & 0xFF);
            dtd[1] = static_cast<uint8_t>((pclk_10khz >> 8) & 0xFF);
            dtd[2] = static_cast<uint8_t>(ew & 0xFF);
            dtd[3] = static_cast<uint8_t>(hblank & 0xFF);
            dtd[4] = static_cast<uint8_t>(((ew >> 8) << 4) | (hblank >> 8));
            dtd[5] = static_cast<uint8_t>(eh & 0xFF);
            dtd[6] = static_cast<uint8_t>(vblank & 0xFF);
            dtd[7] = static_cast<uint8_t>(((eh >> 8) << 4) | (vblank >> 8));
            dtd[8] = static_cast<uint8_t>(hfp & 0xFF);
            dtd[9] = static_cast<uint8_t>(hsync & 0xFF);
            dtd[10] = static_cast<uint8_t>(((vfp & 0x0F) << 4) | (vsync & 0x0F));
            dtd[11] = static_cast<uint8_t>(((hfp >> 8) << 6) | ((hsync >> 8) << 4) |
                                           ((vfp >> 4) << 2) | (vsync >> 4));
            dtd[12] = 0x40; dtd[13] = 0x84; dtd[14] = 0x63;
            dtd[17] = 0x1E;
          }
          memcpy(edid.data() + 72, kName, 18);
          edid[93] = 0x10;
          edid[111] = 0x10;
          edid[126] = 1;
        } else {
          memcpy(edid.data() + 54, kName, 18);
          edid[75] = 0x10;
          edid[93] = 0x10;
          edid[111] = 0x10;
          edid[126] = 2;
        }
        uint8_t sum0 = 0;
        for (int i = 0; i < 127; ++i) sum0 += edid[i];
        edid[127] = static_cast<uint8_t>(0 - sum0);

        uint8_t* cta = edid.data() + 128;
        cta[0] = 0x02;
        cta[1] = 0x03;
        cta[3] = 0xF0;
        uint8_t svd = 0;
        if (ew == 3840 && eh == 2160) {
          if (ehz == 120) svd = 118;
          else if (ehz == 100) svd = 117;
          else if (ehz == 60) svd = 97;
          else if (ehz == 50) svd = 96;
          else if (ehz == 30) svd = 95;
          else if (ehz == 25) svd = 94;
          else if (ehz == 24) svd = 93;
        } else if (ew == 1920 && eh == 1080) {
          if (ehz == 120) svd = 0xBF;
          else if (ehz == 100) svd = 0xC0;
          else if (ehz == 60) svd = 0x90;
          else if (ehz == 50) svd = 0x9F;
          else if (ehz == 24) svd = 0xA0;
        }
        size_t pos = 4;
        if (svd != 0) {
          cta[pos++] = 0x41;
          cta[pos++] = svd;
        }
        uint8_t common_blocks[] = {
            0x23, 0x09, 0x07, 0x07,
            0x65, 0x03, 0x0C, 0x00, 0x10, 0x00,
            0x67, 0xD8, 0x5D, 0xC4, 0x01, 0x78, 0x80, 0x00,
            0xE3, 0x05, 0xC0, 0x00,
            0xE6, 0x06, 0x0E, 0x01, 0x78, 0x60, 0x00,
        };
        if (pclk_10khz > 60000u) common_blocks[17] = 0x60;
        memcpy(cta + pos, common_blocks, sizeof common_blocks);
        pos += sizeof common_blocks;
        cta[2] = static_cast<uint8_t>(pos);
        uint8_t sum1 = 0;
        for (int i = 0; i < 127; ++i) sum1 += cta[i];
        cta[127] = static_cast<uint8_t>(0 - sum1);

        if (!fits_legacy_dtd) {
          auto put_le16 = [](uint8_t* p, uint32_t v) {
            p[0] = static_cast<uint8_t>(v & 0xFFu);
            p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
          };
          uint8_t* did = edid.data() + 256;
          did[0] = 0x70;
          did[1] = 0x12;
          did[2] = 23;
          did[3] = 0x00;
          did[4] = 0x00;
          did[5] = 0x03;
          did[6] = 0x00;
          did[7] = 20;
          uint8_t* t = did + 8;
          const uint32_t pclk_raw =
              static_cast<uint32_t>(std::clamp<uint64_t>(pclk_10khz, 1u, 0x1000000u) - 1u);
          t[0] = static_cast<uint8_t>(pclk_raw & 0xFFu);
          t[1] = static_cast<uint8_t>((pclk_raw >> 8) & 0xFFu);
          t[2] = static_cast<uint8_t>((pclk_raw >> 16) & 0xFFu);
          uint8_t aspect = 4;
          if (ew == eh) aspect = 0;
          else if (uint64_t(ew) * 3 == uint64_t(eh) * 4) aspect = 2;
          else if (uint64_t(ew) * 10 == uint64_t(eh) * 16) aspect = 5;
          t[3] = static_cast<uint8_t>(0x80u | aspect);
          put_le16(t + 4, ew - 1u);
          put_le16(t + 6, hblank - 1u);
          put_le16(t + 8, ((hfp - 1u) & 0x7FFFu) | 0x8000u);
          put_le16(t + 10, hsync - 1u);
          put_le16(t + 12, eh - 1u);
          put_le16(t + 14, vblank - 1u);
          put_le16(t + 16, ((vfp - 1u) & 0x7FFFu) | 0x8000u);
          put_le16(t + 18, vsync - 1u);
          uint8_t dsum = 0;
          for (int i = 1; i < 28; ++i) dsum += did[i];
          did[28] = static_cast<uint8_t>(0 - dsum);
          uint8_t sum2 = 0;
          for (int i = 0; i < 127; ++i) sum2 += did[i];
          did[127] = static_cast<uint8_t>(0 - sum2);
        }

        Value data;
        data.t = Value::kData;
        data.s.assign(reinterpret_cast<const char*>(edid.data()), edid.size());
        std::string x;
        xml(x, data);
        std::vector<uint8_t> bytes(x.begin(), x.end());
        bytes.push_back(0);
        ool_reply(out, bytes);
        out.inband(nullptr, 0);
        out.u32(0);
        out.u32(static_cast<uint32_t>(g_ool.size()));
        return true;
      }
      if (n.cls != "AppleAPFSContainer" || selector != 8 || n.parent < 0) {
        ILOG(kMissing, "io_connect_method_var_output %s selector %u", n.cls.c_str(), selector);
        out.ret = kIOReturnUnsupported;
        return true;
      }
      const Value* disk = g_nodes[n.parent].props.get("BSD Name");
      char hp[path::kMax];
      path::resolve("/private/var", true, hp);
      struct statfs hs{};
      statfs(hp, &hs);
      const uint64_t host = uint64_t{hs.f_blocks} * hs.f_bsize;
      const Value* own = g_nodes[n.parent].props.get("Size");
      const uint64_t size = own ? own->num : host;
      const uint64_t free = size == host ? uint64_t{hs.f_bavail} * hs.f_bsize : size;
      Value info, cont;
      info.t = cont.t = Value::kDict;
      uint64_t volumes = 0;
      for (int c : n.children) {
        const Node& v = g_nodes[c];
        const Value* bsd = v.props.get("BSD Name");
        const Value* role = v.props.get("RoleValue");
        if (v.cls != "AppleAPFSVolume" || !bsd) continue;
        ++volumes;
        const bool data = role && role->num == 0x40;
        Value d;
        d.t = Value::kDict;
        d.dict = {{"Role", make_num(role ? role->num : 0, 32)}, {"fs_free", make_num(free)},
                  {"fs_quota", make_num(0)}, {"fs_reserve", make_num(0)}, {"fs_size", make_num(size)},
                  {"fs_used", make_num(data ? size - free : 0)}};
        info.dict.push_back({bsd->s, std::move(d)});
      }
      cont.dict = {{"Max volume count", make_num(100, 32)}, {"Volume count", make_num(volumes, 32)},
                   {"blksize", make_num(4096, 32)}, {"free", make_num(free)}, {"reserve", make_num(0)},
                   {"size", make_num(size)}, {"used", make_num(size - free)}};
      info.dict.insert(info.dict.begin(), {disk ? disk->s : std::string(), std::move(cont)});
      std::string x;
      xml(x, info);
      std::vector<uint8_t> bytes(x.begin(), x.end());
      bytes.push_back(0);
      ool_reply(out, bytes);
      out.inband(nullptr, 0);
      out.u32(0);
      out.u32(static_cast<uint32_t>(g_ool.size()));
      return true;
    }
    case 2865: case 2866: {
      const bool event_port = kind == Kobj::kIoConnect && (rq.kobj_data & gpu::kEventPortTag);
      const bool gpu_client = conn && conn->type != kHidFastPathClientType &&
                              g_nodes[conn->node].socket.empty() && conforms(g_nodes[conn->node], gpu::kServiceClass);
      const bool gpu_call = (event_port || (gpu_client && conn->type == gpu::kBundleClient)) && !log_on(Log::kTrap);
      if (!event_port && !conn) {
        out.ret = kIOReturnBadArgument;
        return true;
      }
      bool async = rq.id == 2866;
      if (async) {
        uint32_t nref = rd.u32();
        for (uint32_t k = 0; k < nref && k < 8; ++k) rd.u64();
      }
      uint32_t selector = rd.u32();
      const uint32_t input_count = rd.u32();
      uint64_t words[gpulink::kScalars];
      std::vector<uint64_t> scalars;
      const bool local = (event_port || gpu_client) && input_count <= gpulink::kScalars;
      if (!local) scalars.resize(input_count);
      std::span<uint64_t> inputs(local ? words : scalars.data(), input_count);
      rd.scalars(inputs);
      std::string inband = rd.inband();
      uint64_t ool_in = rd.u64(), ool_in_size = rd.u64();
      uint32_t inband_out = rd.u32(), scalar_out = rd.u32();
      uint64_t ool_addr = rd.u64();
      uint64_t ool_out = rd.u64();
      uint64_t ool_written = 0;
      auto method_reply = [&](const void* data, uint32_t size, std::span<const uint64_t> values) {
        out.method_output(data, size, values.data(), scalar_out, ool_written);
      };
      if (event_port) {
        scalar_out = std::min(scalar_out, gpulink::kScalars);
        uint64_t result[gpulink::kScalars] = {};
        std::span<uint64_t> oscal(result, scalar_out);
        int32_t r = gpu::event_method(rq.kobj_data & ~gpu::kEventPortTag, selector, inputs, oscal);
        if (r) {
          ILOG(kMissing, "GPU event port %llu method %u -> %#x",
               (unsigned long long)(rq.kobj_data & ~gpu::kEventPortTag), selector, r);
          out.ret = r;
          return true;
        }
        method_reply(nullptr, 0, oscal);
        return true;
      }
      if (ool_in_size) {
        if (!ool_in || ool_in_size > (64u << 20) || !vm::range_in_guest(ool_in, ool_in_size)) {
          out.ret = kIOReturnBadArgument;
          return true;
        }
        inband.resize(ool_in_size);
        if (!trap::copy_in(inband.data(), ool_in, ool_in_size)) {
          out.ret = kIOReturnBadArgument;
          return true;
        }
      }
      const Connection& cn = *conn;
      const std::string& cls = g_nodes[cn.node].cls;
      const bool transaction_query = cls == "IOSurfaceRoot" &&
                                     (selector == 58 || (selector == 61 && identity::mac()));
      const bool frame_call = !log_on(Log::kTrap) &&
                              ((cls == "IOMobileFramebufferShim" && selector >= 4 && selector <= 6) ||
                               transaction_query);
      const bool credential = cls == "AppleCredentialManager";
      const bool redact_body = (cls == "AppleKeyStore" &&
                                (selector == 10 || selector == 11 || selector == 43)) ||
                               credential;
      if (log_on(Log::kMissing) && !gpu_call && !frame_call) {
        if (!redact_body) {
          char hex[400] = {};
          uint32_t n = rq.size > 24 + 120 ? 120 : rq.size - 24;
          for (uint32_t k = 0; k < n; ++k) snprintf(hex + 3 * k, 4, "%02x ", rq.body[k]);
          logf("  io_connect_method body(%u): %s", rq.size, hex);
        }
        if (credential)
          logf("IOConnectCall %s type %u selector %u", cls.c_str(), cn.type, selector);
        else
          logf("IOConnectCall %s type %u selector %u (in %zu/%zu, out %u/%u/%llu)", cls.c_str(), cn.type,
               selector, inputs.size(), inband.size(), scalar_out, inband_out, (unsigned long long)ool_out);
      }
      if (inband_out > 4096) inband_out = 4096;
      scalar_out = std::min(scalar_out, gpulink::kScalars);
      if (gpu_client) {
        uint64_t result[gpulink::kScalars] = {};
        std::span<uint64_t> oscal(result, scalar_out);
        std::vector<uint8_t> so;
        int32_t r = gpu::method(cn.type, selector, inputs, inband, ool_addr && ool_out ? ool_out : inband_out,
                                oscal, so);
        if (r) {
          ILOG(kMissing, "GPU client %#x method %u -> %#x", cn.type, selector, r);
          out.ret = r;
          return true;
        }
        if (ool_addr && ool_out) {
          if (so.size() > ool_out || !vm::range_in_guest(ool_addr, so.size()) ||
              (!so.empty() && !trap::copy_out(ool_addr, so.data(), so.size()))) {
            out.ret = kIOReturnBadArgument;
            return true;
          }
          ool_written = so.size();
          inband_out = 0;
        } else {
          inband_out = static_cast<uint32_t>(so.size());
        }
        method_reply(so.data(), inband_out, oscal);
        return true;
      }
      std::vector<uint8_t> obytes(inband_out);
      std::vector<uint64_t> oscal(scalar_out);
      if (!g_nodes[cn.node].socket.empty()) {
        if (async) { out.ret = kIOReturnUnsupported; return true; }
        const bool ool = ool_addr && ool_out;
        std::vector<uint8_t> so;
        {
          std::lock_guard<std::mutex> hold(package_lock(rq.kobj_data));
          Connection* live = g_conns.at(rq.kobj_data);
          if (!live || live->package_fd < 0) { out.ret = iokit_package::kNotAttached; return true; }
          bool broken = false;
          out.ret = iokit_package::exchange(live->package_fd, iokit_package::kMethod,
                                            static_cast<uint32_t>(proc::self_pid()), selector, scalars, inband,
                                            scalar_out, ool ? static_cast<uint32_t>(std::min<uint64_t>(ool_out, iokit_package::kMaxBytes)) : inband_out,
                                            &oscal, &so, &broken);
          if (broken) {
            logf("ikernel: IOKit service %s of a package: its daemon did not answer selector %u (%#x)", cls.c_str(),
                 selector, static_cast<uint32_t>(out.ret));
            close_package(*live);
          }
        }
        if (out.ret) return true;
        oscal.resize(scalar_out);
        if (ool) {
          if (so.size() > ool_out || !vm::range_in_guest(ool_addr, so.size()) ||
              (!so.empty() && !trap::copy_out(ool_addr, so.data(), so.size()))) {
            out.ret = kIOReturnBadArgument;
            return true;
          }
          ool_written = so.size();
          inband_out = 0;
        } else {
          obytes = so;
          inband_out = static_cast<uint32_t>(so.size());
        }
      } else if (cls == "IOHIDResource") {
        out.ret = async ? kIOReturnUnsupported : button_method(*conn, selector, scalars, inband);
        if (out.ret) return true;
      } else if (cls == "AppleAPFSContainer" && selector == 0 && inband.size() == 504 && inband_out == 4 &&
                 identity::homeview()) {
        const char* label = inband.data() + 56;
        if (memcmp(inband.data(), "apfsuuid", 8) || label[36] || !persona_label(label)) {
          out.ret = kIOReturnBadArgument;
          return true;
        }
        if (lsetxattr(path::root(), kUserLabel, label, 36, XATTR_CREATE) != 0 &&
            (errno != EEXIST || user_label() != label)) {
          out.ret = kIOReturnNoSpace;
          return true;
        }
        memcpy(obytes.data(), &kUserVolume, 4);
      } else if (cls == "AppleAPFSContainer" && selector == 9 && inband.size() >= 4 && inband_out >= 2) {
        uint32_t idx;
        memcpy(&idx, inband.data(), 4);
        static const uint16_t kRoles[] = {0x1, 0x40, 0x10, 0x8, 0xC0, 0x100, 0x140, 0x2};
        if (idx >= std::size(kRoles) || (idx == kUserVolume && !identity::homeview())) {
          out.ret = kIOReturnNotFound;
          return true;
        }
        memcpy(obytes.data(), &kRoles[idx], 2);
      } else if (cls == "AppleAPFSContainer" &&
                 (selector == 19 || selector == 55 || selector == 14 || selector == 13)) {
        auto has_volume = [&](uint32_t idx) {
          const Node& cont = g_nodes[cn.node];
          uint32_t vol_idx = 0;
          for (int child : cont.children) {
            if (child < 0 || static_cast<size_t>(child) >= g_nodes.size()) continue;
            if (g_nodes[child].cls != "AppleAPFSVolume") continue;
            if (vol_idx == idx) return true;
            ++vol_idx;
          }
          return false;
        };
        if (selector == 19) {
          if (inband.size() < 4 || inband_out < 2) {
            out.ret = kIOReturnBadArgument;
            return true;
          }
          uint32_t idx;
          memcpy(&idx, inband.data(), 4);
          if (!has_volume(idx)) {
            out.ret = kIOReturnNotFound;
            return true;
          }
          uint16_t state = 0;
          memcpy(obytes.data(), &state, 2);
          inband_out = 2;
        } else if (selector == 55) {
          if (inband.size() < 4 || inband_out < 8) {
            out.ret = kIOReturnBadArgument;
            return true;
          }
          uint32_t idx;
          memcpy(&idx, inband.data(), 4);
          if (!has_volume(idx)) {
            out.ret = kIOReturnNotFound;
            return true;
          }
          uint64_t count = 0;
          memcpy(obytes.data(), &count, 8);
          inband_out = 8;
        } else if (selector == 14) {
          if (inband.size() < 8 || inband_out < 8) {
            out.ret = kIOReturnBadArgument;
            return true;
          }
          uint32_t idx;
          memcpy(&idx, inband.data(), 4);
          if (!has_volume(idx)) {
            out.ret = kIOReturnNotFound;
            return true;
          }
          uint64_t count = 0;
          memcpy(obytes.data(), &count, 8);
          inband_out = 8;
        } else {
          if (inband.size() < 24) {
            out.ret = kIOReturnBadArgument;
            return true;
          }
          uint32_t idx;
          memcpy(&idx, inband.data(), 4);
          if (!has_volume(idx)) {
            out.ret = kIOReturnNotFound;
            return true;
          }
          out.ret = 0x0000c002;
          return true;
        }
      } else if (cls == "AppleAPFSContainer" && selector == 44) {
        if (inband.size() < 17 || inband_out < 108) {
          out.ret = kIOReturnBadArgument;
          return true;
        }
        auto parse_uuid = [](const std::string& s, uint8_t out_uuid[16]) -> bool {
          if (s.size() != 36) return false;
          auto hex = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
          };
          size_t bi = 0;
          for (size_t i = 0; i < 36;) {
            if (i == 8 || i == 13 || i == 18 || i == 23) {
              if (s[i++] != '-') return false;
              continue;
            }
            const int hi = hex(s[i++]);
            const int lo = hex(s[i++]);
            if (hi < 0 || lo < 0) return false;
            out_uuid[bi++] = static_cast<uint8_t>((hi << 4) | lo);
          }
          return bi == 16;
        };
        const uint8_t limit = std::min<uint8_t>(static_cast<uint8_t>(inband[16]), 100);
        uint8_t count = 0;
        bool matched = false;
        uint32_t vol_idx = 0;
        for (int c : g_nodes[cn.node].children) {
          if (c < 0 || static_cast<size_t>(c) >= g_nodes.size()) continue;
          const Node& v = g_nodes[c];
          if (v.cls != "AppleAPFSVolume") continue;
          uint8_t raw[16];
          const Value* vg = v.props.get("VolGroupUUID");
          if (vg && vg->t == Value::kString && parse_uuid(vg->s, raw) &&
              memcmp(raw, inband.data(), 16) == 0) {
            matched = true;
            if (count < limit && vol_idx <= 0xff) obytes[8 + count++] = static_cast<uint8_t>(vol_idx);
          }
          ++vol_idx;
        }
        if (!matched) {
          out.ret = kIOReturnNotFound;
          return true;
        }
        obytes[0] = count;
        inband_out = 108;
      } else if (cn.type == kHidFastPathClientType) {
        if (selector > 2) { out.ret = kIOReturnUnsupported; return true; }
        if (selector == 2 && cn.fast_path) {
          const MotionSensor* m = motion_sensor_of(cn.node);
          uint64_t max_age_ns = 250000000ull;
          uint32_t rate_us = 0;
          if (m && hostlink::sensor_interval_of(m->sensor, &rate_us) && rate_us > 0) {
            const uint64_t window = static_cast<uint64_t>(rate_us) * 2000ull + 50000000ull;
            if (window > max_age_ns) max_age_ns = std::min<uint64_t>(window, 2000000000ull);
          }
          auto copy_latest = [&](auto* slot) {
            if (!slot) {
              __atomic_store_n(cn.fast_path, 0u, __ATOMIC_RELEASE);
              return;
            }
            shm::Hold hold(slot->lock);
            const uint64_t now = now_ns();
            if (slot->time_ns && now >= slot->time_ns && now - slot->time_ns < max_age_ns) {
              memcpy(cn.fast_path + 1, &slot->event, sizeof slot->event);
              __atomic_store_n(cn.fast_path, static_cast<uint32_t>(sizeof slot->event),
                               __ATOMIC_RELEASE);
            } else {
              __atomic_store_n(cn.fast_path, 0u, __ATOMIC_RELEASE);
            }
          };
          if (m && m->sensor == hostlink::kCompassMotion) {
            if (!g_latest_compass_motion) {
              __atomic_store_n(cn.fast_path, 0u, __ATOMIC_RELEASE);
            } else {
              shm::Hold hold(g_latest_compass_motion->lock);
              const uint64_t now = now_ns();
              if (g_latest_compass_motion->time_ns && now >= g_latest_compass_motion->time_ns &&
                  now - g_latest_compass_motion->time_ns < max_age_ns) {
                HidCompassMotionEvent ev = g_latest_compass_motion->event;
                ev.h.sender = g_nodes[cn.node].id;
                ev.usage = static_cast<uint16_t>(m->usage);
                memcpy(cn.fast_path + 1, &ev, sizeof ev);
                __atomic_store_n(cn.fast_path, static_cast<uint32_t>(sizeof ev), __ATOMIC_RELEASE);
              } else {
                __atomic_store_n(cn.fast_path, 0u, __ATOMIC_RELEASE);
              }
            }
          } else {
            copy_latest(g_latest_motion);
          }
        }
      } else if (cls == "AppleM2ScalerCSCDriver" && !async) {
        const char* exe_base = strrchr(g_exe_path, '/');
        constexpr size_t kTransferSize = 0x1b0;
        if (scalars.size() > 16 || (selector == 1 && inband.size() > kTransferSize) ||
            (strcmp(exe_base ? exe_base + 1 : g_exe_path, "backboardd") == 0 &&
             !gpu::kept_from_here() && gpu::has_host())) {
          out.ret = kIOReturnUnsupported;
          return true;
        }
        bool has_event_port = false;
        for (uint64_t s : scalars) {
          if (s && s <= 0xffffffffu && swap_event_name(static_cast<uint32_t>(s))) {
            has_event_port = true;
            break;
          }
        }
        if (!has_event_port && selector == 1 && inband.size() == kTransferSize) {
          for (size_t o = 0x70; o + 4 <= inband.size(); o += 4) {
            uint32_t w = 0;
            memcpy(&w, inband.data() + o, 4);
            if (w && swap_event_name(w)) {
              has_event_port = true;
              break;
            }
          }
        }
        if (has_event_port) {
          out.ret = kIOReturnUnsupported;
          return true;
        }
        out.ret = scaler::method(selector, inband);
        if (out.ret) return true;
      } else if (cls == "IOSurfaceRoot" && async) {
        ILOG(kMissing, "IOSurface async method %u: accepted", selector);
      } else if (cls == "IOSurfaceRoot") {
        if (transaction_query) {
          if (inband_out || ool_out) { out.ret = kIOReturnBadArgument; return true; }
          selector = 58;
        }
        iosurface::Props props;
        bool have = selector == 0 && surface_props(inband, &props);
        if (selector == 0 && !have) { out.ret = kIOReturnBadArgument; return true; }
        std::vector<uint8_t> so;
        int32_t r = iosurface::method(selector, scalars, inband, have ? &props : nullptr, oscal, so);
        if (r) {
          if (!frame_call) ILOG(kMissing, "IOSurface method %u -> %#x", selector, r);
          out.ret = r;
          return true;
        }
        if (ool_addr && ool_out) {
          if (so.size() > ool_out) {
            out.ret = kIOReturnNoSpace;
            return true;
          }
          if (!so.empty() && !trap::copy_out(ool_addr, so.data(), so.size())) {
            out.ret = kIOReturnBadArgument;
            return true;
          }
          ool_written = so.size();
          inband_out = 0;
        } else {
          if (selector == 10 && so.size() > inband_out) {
            out.ret = kIOReturnNoSpace;
            return true;
          }
          if (so.size() > inband_out) so.resize(inband_out);
          if (!so.empty() || selector == 0 || selector == 4 || selector == 13 || selector == 34) {
            obytes = so;
            inband_out = static_cast<uint32_t>(so.size());
          }
        }
      } else if (cls == "IOMobileFramebufferShim") {
        if (selector == 8 && scalar_out >= 2) {
          oscal[0] = kPanelWidth;
          oscal[1] = kPanelHeight;
        } else if (selector == 28 && scalar_out >= 1) {
          oscal[0] = kPanelPpi;
        } else if (selector == 29 && inband_out >= 8) {
          const uint32_t ppi = kPanelPpi ? kPanelPpi : 227;
          float area_in[2] = {static_cast<float>(kPanelHeight) / ppi,
                              static_cast<float>(kPanelWidth) / ppi};
          memcpy(obytes.data(), area_in, 8);
        } else if (selector == 12 && !scalars.empty()) {
          const bool on = scalars[0] != 0;
          g_panel_on->store(on, std::memory_order_release);
          hostlink::power(on);
          if (!on) {
            swaps_blank();
            if (identity::mac()) hostlink::cursor_pos(0, 0, 0, 0, kPanelWidth, kPanelHeight, false);
          }
        } else if (selector == 55 && scalars.size() == 1 && scalars[0] == 9 && inband.size() == 72) {
          float m[9];
          for (int i = 0; i < 9; ++i) {
            int64_t v;
            memcpy(&v, inband.data() + 8 * i, 8);
            m[i] = static_cast<float>(static_cast<double>(v) / 4294967296.0);
          }
          uint64_t gen = 0;
          {
            std::lock_guard<std::mutex> hold(g_color_matrix_lock);
            hostlink::color_matrix(m);
            gen = ++g_color_matrix_gen;
          }
          gpu::color_matrix(m, gen);
        } else if (selector == 18 && scalar_out >= 1) {
          oscal[0] = 1;
        } else if (is_apple_tv() && selector == 57 && scalar_out >= 1) {
          oscal[0] = 4;
        } else if (selector == 25 && scalar_out >= 1) {
          oscal[0] = is_apple_tv() ? 1u : g_panel_on->load(std::memory_order_acquire);
        } else if (is_apple_tv() && selector == 23 && scalars.size() >= 2) {
          auto has_element_id = [](const Value* arr, uint64_t id) {
            if (!arr || arr->t != Value::kArray) return false;
            for (const auto& elem : arr->arr) {
              const Value* elem_id = elem.get("ID");
              if (elem_id && elem_id->t == Value::kNumber && elem_id->num == id) return true;
            }
            return false;
          };
          const Node& fb_node = g_nodes[cn.node];
          if ((scalars[0] && !has_element_id(fb_node.props.get("ColorElements"), scalars[0])) ||
              (scalars[1] && !has_element_id(fb_node.props.get("TimingElements"), scalars[1]))) {
            out.ret = kIOReturnUnsupported;
            return true;
          }
          if (scalars[0]) g_tv_color_mode->store(static_cast<uint32_t>(scalars[0]), std::memory_order_release);
          if (scalars[1]) g_tv_timing_mode->store(static_cast<uint32_t>(scalars[1]), std::memory_order_release);
        } else if (is_apple_tv() && selector == 79 && scalars.size() >= 2 && scalars[0] == 0x41 && inband_out >= 12) {
          uint32_t cm = g_tv_color_mode->load(std::memory_order_acquire);
          uint32_t tm = g_tv_timing_mode->load(std::memory_order_acquire);
          memcpy(obytes.data() + 4, &cm, 4);
          memcpy(obytes.data() + 8, &tm, 4);
        } else if (selector == 74 && !scalars.empty() && scalar_out >= 2) {
          if (frame_info_told() && scalars[0] < kFrameInfoCount) {
            oscal[0] = kFrameInfoCount;
            oscal[1] = 1;
            const char* name = kFrameInfoNames[scalars[0]];
            if (strlen(name) < inband_out) memcpy(obytes.data(), name, strlen(name));
          } else if (scalars[0] != 0) {
            out.ret = kIOReturnBadArgument;
            return true;
          }
        } else if (selector == 73 && scalars.size() >= 2 && scalars[0] == kFrameInfoType) {
          std::lock_guard<std::mutex> hold(g_frame_info.lock);
          g_frame_info.mask = static_cast<uint32_t>(scalars[1]) & ((1u << kFrameInfoCount) - 1);
        } else if (selector == 72 && scalars.size() >= 3 && scalars[2] == kFrameInfoType) {
          frame_info_enable(scalars[0] != 0);
        } else if (selector == 4 && scalar_out >= 1) {
          static uint32_t swap_id = 0;
          oscal[0] = ++swap_id;
          home_cores::end();
        } else if (selector == 5 && inband.size() >= (identity::tv() ? 0xecu : 0xacu)) {
          static thread_local bool frame_thread = false;
          if (!frame_thread) {
            frame_thread = true;
            gpu::frame_thread(true);
          }
          if (log_on(Log::kMissing)) {
            char line[1024];
            constexpr int kLineCap = static_cast<int>(sizeof line) - 1;
            int n = 0;
            for (size_t o = 0; o + 4 <= inband.size() && n < 980; o += 4) {
              uint32_t v;
              memcpy(&v, inband.data() + o, 4);
              if (v) {
                int wrote = snprintf(line + n, sizeof line - n, "%zx:%x ", o, v);
                if (wrote < 0) break;
                n = wrote >= kLineCap - n ? kLineCap : n + wrote;
              }
            }
            line[n] = 0;
            logf("  SwapEnd state: %s", line);
          }
          const size_t delta = (identity::tv() || inband.size() >= 0x830) ? 0x40 : 0;
          uint32_t ids[5];
          memcpy(ids, inband.data() + 0x98 + delta, sizeof ids);
          uint64_t stamps[7];
          memcpy(stamps, inband.data(), sizeof stamps);
          if (log_on(Log::kFrames)) {
            const long long now = static_cast<long long>(commpage::absolute_time());
            char line[200];
            constexpr int kLineCap = static_cast<int>(sizeof line) - 1;
            int n = 0;
            for (uint64_t t : stamps) {
              int wrote = snprintf(line + n, sizeof line - n, " %lld",
                                   t ? (static_cast<long long>(t) - now) * 1000000 / static_cast<long long>(commpage::kFrequency) : 0);
              if (wrote < 0) break;
              n = wrote >= kLineCap - n ? kLineCap : n + wrote;
            }
            line[n] = 0;
            logf("frame info: swap %u given with timestamps (us from now):%s", ids[0], line);
          }
          const bool mac = identity::mac();
          constexpr uint32_t kCursorLayer = 1u << 1;
          uint32_t active_mask = 0;
          if (mac && inband.size() >= 0x150 + delta) {
            memcpy(&active_mask, inband.data() + 0x14c + delta, sizeof active_mask);
          }
          const bool cursor_only = active_mask == kCursorLayer;
          Swap swap;
          swap.id = ids[0];
          swap.requested = delta ? 0 : stamps[0];
          for (int l = 1; !cursor_only && l <= 4 && !swap.surface; ++l) {
            if (!ids[l]) continue;
            if (mac && l == 2) continue;
            if (l > 1) {
              iosurface::Props lay;
              void* base = nullptr;
              if (!iosurface::hold(ids[l], &lay, &base)) continue;
              const bool full = lay.width >= kPanelWidth / 2 && lay.height >= kPanelHeight / 2;
              if (!full && !said_before(0xC0500000ull | (static_cast<uint64_t>(l) << 16) | lay.width)) {
                logf("iokit: SwapEnd skipped overlay layer %d surf=%u (%lux%lu bpr=%lu)",
                     l, ids[l], (unsigned long)lay.width, (unsigned long)lay.height,
                     (unsigned long)lay.bytes_per_row);
              }
              iosurface::unhold(ids[l]);
              if (!full) continue;
            }
            swap.surface = ids[l];
          }
          if (!cursor_only && inband.size() >= 0x14c + delta)
            for (int l = 0; l < 4; ++l) {
              if (!ids[l + 1]) continue;
              if (mac && l == 1) continue;
              SwapLayer layer{ids[l + 1], {}, {}, nullptr, false};
              memcpy(layer.src, inband.data() + 0xac + delta + 0x10 * l, 16);
              memcpy(layer.dst, inband.data() + 0x10c + delta + 0x10 * l, 16);
              iosurface::Props lp;
              void* base;
              const uint32_t id = layer.surface;
              if (iosurface::hold(id, &lp, &base)) {
                layer.held = std::shared_ptr<void>(base, [id](void*) { iosurface::unhold(id); });
                layer.ycbcr = lp.plane_count != 0 && scaler::knows(lp);
                layer.presentable = valid_picture_layout(lp);
              }
              swap.layers.push_back(layer);
            }
          if (inband.size() >= 0x2d0 + delta) {
            for (int slot = 0; slot < 5; ++slot) {
              uint32_t ports[2];
              uint64_t values[2];
              memcpy(&ports[0], inband.data() + 0x2a8 + delta + 4 * slot, 4);
              memcpy(&ports[1], inband.data() + 0x2bc + delta + 4 * slot, 4);
              memcpy(&values[0], inband.data() + 0x50 + 8 * slot, 8);
              memcpy(&values[1], inband.data() + 0x78 + 8 * slot, 8);
              if (uint64_t name = swap_event_name(ports[0])) swap.waits.push_back({name, values[0]});
              if (uint64_t name = swap_event_name(ports[1])) swap.signals.push_back({name, values[1]});
            }
          }
          if (active_mask & kCursorLayer) update_cursor_layer(inband, ids[2], delta);
          if (!mac || swap.surface || Composer::composes(swap) || !swap.waits.empty() || !swap.signals.empty()) {
            swap_end(std::move(swap));
          }
        }
      } else if (conforms(g_nodes[cn.node], "AppleSMC")) {
        constexpr size_t kBlock = 0xa8, kResult = 0x28, kCommand = 0x2a;
        constexpr uint8_t kGetKeyFromIndex = 8, kKeyNotFound = 0x84, kKeyIndexRangeError = 0xb8;
        if (selector > 2) { out.ret = kIOReturnUnsupported; return true; }
        if (selector == 2) {
          if (inband.size() < kBlock || inband_out < kBlock) { out.ret = kIOReturnBadArgument; return true; }
          inband_out = kBlock;
          memcpy(obytes.data(), inband.data(), kBlock);
          const uint8_t command = static_cast<uint8_t>(inband[kCommand]);
          obytes[kResult] = command == kGetKeyFromIndex ? kKeyIndexRangeError : kKeyNotFound;
        }
      } else if (cls == "AppleKeyStore" && selector == 7 && scalar_out >= 1) {
        oscal[0] = 2 | 4;
      } else if (cls == "AppleKeyStore" && selector == 10) {
        const int32_t handle = !scalars.empty() ? static_cast<int32_t>(scalars[0]) : 0;
        const uint32_t cls_id = scalars.size() > 1 ? static_cast<uint32_t>(scalars[1]) : 0;
        std::vector<uint8_t> wrapped;
        const int32_t r = aks::wrap_key(handle, cls_id,
                                        reinterpret_cast<const uint8_t*>(inband.data()),
                                        inband.size(), wrapped);
        if (r) { out.ret = r; return true; }
        if (inband_out < wrapped.size()) { out.ret = kIOReturnNoSpace; return true; }
        inband_out = static_cast<uint32_t>(wrapped.size());
        obytes.assign(wrapped.begin(), wrapped.end());
        if (scalar_out >= 1) oscal[0] = cls_id;
      } else if (cls == "AppleKeyStore" && selector == 11) {
        const int32_t handle = !scalars.empty() ? static_cast<int32_t>(scalars[0]) : 0;
        const uint32_t cls_wanted = scalars.size() > 1 ? static_cast<uint32_t>(scalars[1]) : 0;
        std::vector<uint8_t> plain;
        const int32_t r = aks::unwrap_key(handle, cls_wanted,
                                          reinterpret_cast<const uint8_t*>(inband.data()),
                                          inband.size(), plain);
        if (r) { out.ret = r; return true; }
        if (inband_out < plain.size()) { out.ret = kIOReturnNoSpace; return true; }
        inband_out = static_cast<uint32_t>(plain.size());
        obytes.assign(plain.begin(), plain.end());
        aks::crypto::secure_zero(plain.data(), plain.size());
      } else if (cls == "AppleKeyStore" && (selector == 17 || selector == 35)) {
        constexpr uint8_t state[] = {0x31, 10, 0x30, 8, 0x0c, 3, 's', 'l', 's', 0x02, 1, 3};
        if (scalars.size() != 1 || !inband.empty() || scalar_out != 0) {
          out.ret = kIOReturnBadArgument;
          return true;
        }
        if (inband_out < sizeof state) { out.ret = kIOReturnNoSpace; return true; }
        inband_out = sizeof state;
        memcpy(obytes.data(), state, sizeof state);
      } else if (cls == "AppleKeyStore" && selector == 43) {
        if (async) {
          out.ret = kIOReturnUnsupported;
          return true;
        }
        if (scalars.size() != 1 || inband.empty() || scalar_out != 0) {
          out.ret = kIOReturnBadArgument;
          return true;
        }
        std::vector<uint8_t> resp;
        std::string unsupported_op;
        int32_t r = aks::ref_key_method(static_cast<int32_t>(scalars[0]),
                                        reinterpret_cast<const uint8_t*>(inband.data()), inband.size(), resp,
                                        aks::default_random, nullptr, &unsupported_op);
        if (r) {
          if (!unsupported_op.empty())
            ILOG(kMissing, "AppleKeyStore ref_key: operation \"%s\" is not modelled",
                 aks::printable_op(unsupported_op).c_str());
          ILOG(kMissing, "AppleKeyStore ref_key -> %#x (in %zu)", r, inband.size());
          out.ret = r;
          return true;
        }
        if (ool_out) {
          if (!ool_addr) {
            out.ret = kIOReturnBadArgument;
            return true;
          }
          if (resp.size() > ool_out) {
            out.ret = kIOReturnNoSpace;
            return true;
          }
          if (!resp.empty() && !trap::copy_out(ool_addr, resp.data(), resp.size())) {
            out.ret = kIOReturnBadArgument;
            return true;
          }
          ool_written = resp.size();
          inband_out = 0;
        } else {
          if (resp.size() > inband_out) {
            out.ret = kIOReturnNoSpace;
            return true;
          }
          obytes.assign(resp.begin(), resp.end());
          inband_out = static_cast<uint32_t>(resp.size());
        }
      } else if (is_apple_tv() && cls == "IOAVController") {
        if (selector == 6 || selector == 9 || selector == 10) {
          if (selector == 9) g_panel_on->store(true, std::memory_order_release);
          else if (selector == 10) g_panel_on->store(false, std::memory_order_release);
          else if (!scalars.empty())
            g_panel_on->store(scalars[0] != 0, std::memory_order_release);
        } else {
          out.ret = kIOReturnUnsupported;
          return true;
        }
      } else if (cls == "IOPMrootDomain" && selector == 17 && scalar_out >= 1) {
        oscal[0] = 1;
      } else if (conforms(g_nodes[cn.node], "IOHIDEventService")) {
        int slot = g_nodes[cn.node].keyboard;
        if (selector == 3 && slot >= 0 && scalars.size() == 3 && scalars[0] == 8 && scalars[1] >= 1 && scalars[1] <= 3) {
          std::lock_guard<std::mutex> hold(g_hid_lock);
          if (current_input(g_nodes[cn.node], cn.generation)) {
            uint32_t bit = 1u << (scalars[1] - 1);
            auto& k = g_keyboards[slot];
            k.leds = scalars[2] ? k.leds | bit : k.leds & ~bit;
            hostlink::keyboard_leds(slot, k.source, k.leds);
          }
        } else if (selector == 3 && g_nodes[cn.node].gamepad >= 0 && scalars.size() == 3 &&
            scalars[0] == 8 && scalars[1] >= 0x4f && scalars[1] <= 0x52) {
          std::lock_guard<std::mutex> hold(g_hid_lock);
          if (current_input(g_nodes[cn.node], cn.generation)) {
            uint32_t bit = 1u << (scalars[1] - 0x4f);
            hostlink::player_light(g_nodes[cn.node].gamepad, bit, scalars[2] ? bit : 0);
          }
        } else if (selector == 2) {
          const auto& n = g_nodes[cn.node].props;
          const Value* page = n.get("PrimaryUsagePage");
          const Value* usage = n.get("PrimaryUsage");
          if (page && page->num == kUsagePageSensor && usage && usage->num == kUsageDeviceOrientation &&
              !scalars.empty() && scalars[0] == 10) {
            struct {
              HidEventHeader h;
              HidOrientationEventData e;
            } __attribute__((packed)) oq{};
            oq.h.timestamp = commpage::absolute_time();
            oq.h.sender = g_nodes[cn.node].id;
            oq.h.options = kHidOptAbsolute;
            oq.h.event_count = 1;
            oq.e.size = sizeof oq.e;
            oq.e.type = 10;
            oq.e.orientation_type = 1;
            uint32_t cur_orient = g_buttons ? g_buttons->orientation.load(std::memory_order_acquire) : 1;
            if (cur_orient < 1 || cur_orient > 6) cur_orient = 1;
            oq.e.usage = 100 + cur_orient;
            if (ool_addr && ool_out) {
              if (ool_out < sizeof oq || !trap::copy_out(ool_addr, &oq, sizeof oq)) {
                out.ret = kIOReturnBadArgument;
                return true;
              }
              ool_written = sizeof oq;
              inband_out = 0;
            } else {
              if (inband_out < sizeof oq) { out.ret = kIOReturnBadArgument; return true; }
              inband_out = sizeof oq;
              memcpy(obytes.data(), &oq, sizeof oq);
            }
          } else {
            struct {
              HidEventHeader h;
              HidKeyboardEventData e;
            } __attribute__((packed)) q{};
            HidKeyboardEventData match{};
            if (inband.size() >= sizeof q) memcpy(&match, inband.data() + sizeof q.h, sizeof match);
            if (!page || page->num != kUsagePageTelephony || !usage || usage->num != kUsageTelephonyPhone ||
                scalars.empty() || scalars[0] != 3 || match.usage_page != kUsagePageTelephony ||
                match.usage != kUsageRinger) {
              out.ret = kIOReturnUnsupported;
              return true;
            }
            q.h.timestamp = commpage::absolute_time();
            q.h.sender = g_nodes[cn.node].id;
            q.h.options = kHidOptAbsolute;
            q.h.event_count = 1;
            q.e.size = sizeof q.e;
            q.e.type = 3;
            q.e.options = kHidOptAbsolute;
            q.e.usage_page = kUsagePageTelephony;
            q.e.usage = kUsageRinger;
            {
              std::lock_guard<std::mutex> hold(g_hid_lock);
              q.e.down = g_ringer_on;
            }
            if (ool_addr && ool_out) {
              if (ool_out < sizeof q || !trap::copy_out(ool_addr, &q, sizeof q)) {
                out.ret = kIOReturnBadArgument;
                return true;
              }
              ool_written = sizeof q;
              inband_out = 0;
            } else {
              if (inband_out < sizeof q) { out.ret = kIOReturnBadArgument; return true; }
              inband_out = sizeof q;
              memcpy(obytes.data(), &q, sizeof q);
            }
          }
        } else if (selector > 1) {
          out.ret = kIOReturnUnsupported;
          return true;
        }
      } else if (cls == "AppleCredentialManager") {
        ILOG(kMissing, "ACM command %#x, selector %u",
             inband.size() > 4 ? static_cast<uint8_t>(inband[4]) : 0, selector);
        const bool command = selector == 0 && inband.size() >= 8 && !memcmp(inband.data(), "DRCS", 4);
        if (command && identity::mac()) {
          MacCredentials& mac = mac_credentials();
          std::lock_guard<std::mutex> hold(mac.lock);
          std::vector<uint8_t> answer;
          const auto served = mac.contexts.serve(
              reinterpret_cast<const uint8_t*>(inband.data()), inband.size(), inband_out, answer,
              [](const std::string& password) {
                const bool ok = mac_admin_password(password);
                logf("iokit: the credential manager %s a password", ok ? "takes" : "refuses");
                return ok;
              });
          if (served == acm::Contexts::Answer::kNoRoom) { out.ret = kIOReturnNoSpace; return true; }
          if (served == acm::Contexts::Answer::kDone) {
            method_reply(answer.data(), static_cast<uint32_t>(answer.size()), oscal);
            return true;
          }
        }
        if (selector == 2 && scalar_out >= 1) {
          oscal[0] = 0;
        } else if (selector == 0 && inband.size() >= 8 && !memcmp(inband.data(), "DRCS", 4) &&
                   (static_cast<uint8_t>(inband[4]) == 0x24 || static_cast<uint8_t>(inband[4]) == 0x34)) {
          if (inband_out < 21) { out.ret = kIOReturnBadArgument; return true; }
          inband_out = 21;
          obytes.assign(21, 0);
          if (identity::mac()) {
            if (getrandom(obytes.data(), 16, 0) != 16) { out.ret = kIOReturnNoResources; return true; }
            uint8_t seed[acm::kSeedSize];
            if (getrandom(seed, sizeof seed, 0) != sizeof seed) { out.ret = kIOReturnNoResources; return true; }
            MacCredentials& mac = mac_credentials();
            std::lock_guard<std::mutex> hold(mac.lock);
            mac.contexts.add(obytes.data(), seed);
          } else {
            shm::Hold hold(g_acm->lock);
            if (!aks::default_random(obytes.data(), 16) ||
                !g_acm->contexts.create(obytes.data(), proc::self_pid())) {
              out.ret = kIOReturnNoResources;
              return true;
            }
          }
        } else if (selector == 0 && inband.size() >= 8 && !memcmp(inband.data(), "DRCS", 4)) {
          switch (static_cast<uint8_t>(inband[4])) {
            case 0x02: {
              if (!identity::mac()) {
                shm::Hold hold(g_acm->lock);
                g_acm->contexts.remove(inband.data(), inband.size(), proc::self_pid());
              }
              inband_out = 0;
              break;
            }
            case 0x13: {
              if (!identity::mac()) {
                shm::Hold hold(g_acm->lock);
                if (!g_acm->contexts.export_id(inband.data(), inband.size(), proc::self_pid())) {
                  out.ret = kIOReturnNotFound;
                  return true;
                }
              }
              inband_out = 0;
              break;
            }
            case 0x05: case 0x06: case 0x09:
              inband_out = 0;
              break;
            case 0x16:
              if (!identity::mac()) { out.ret = kIOReturnUnsupported; return true; }
              inband_out = 0;
              break;
            case 0x12: case 0x25: {
              bool non_zero = false;
              if (!acm::external_form_request(inband.data(), inband.size(), non_zero)) {
                out.ret = kIOReturnBadArgument;
                return true;
              }
              const uint32_t need = static_cast<uint8_t>(inband[4]) == 0x25 ? 9u : 5u;
              if (inband_out < need) { out.ret = kIOReturnNoSpace; return true; }
              inband_out = need;
              obytes.assign(inband_out, 0);
              const uint32_t valid = non_zero ? 1u : 0u;
              memcpy(obytes.data(), &valid, 4);
              if (need == 9u && non_zero) {
                const uint32_t tracking = 1u;
                memcpy(obytes.data() + 5, &tracking, 4);
              }
              break;
            }
            case 0x28: case 0x29: {
              const bool write = inband[4] == 0x28;
              if (identity::mac()) {
                if (write) { out.ret = kIOReturnUnsupported; return true; }
                if (inband_out < 4) { out.ret = kIOReturnNoSpace; return true; }
                inband_out = 4;
                obytes.assign(4, 0);
                break;
              }
              acm::DataReply result;
              {
                shm::Hold hold(g_acm->lock);
                const int32_t pid = proc::self_pid();
                result = write ? g_acm->contexts.set_empty(inband.data(), inband.size(), pid)
                               : g_acm->contexts.read(inband.data(), inband.size(), obytes.data(),
                                                      inband_out, aks::default_random, pid);
              }
              switch (result) {
                case acm::DataReply::kInvalid: out.ret = kIOReturnBadArgument; return true;
                case acm::DataReply::kMissing: out.ret = kIOReturnNotFound; return true;
                case acm::DataReply::kNoSpace: out.ret = kIOReturnNoSpace; return true;
                case acm::DataReply::kRandomError: out.ret = kIOReturnNoResources; return true;
                case acm::DataReply::kOk:
                  if (write) {
                    inband_out = 0;
                    break;
                  }
                  method_reply(obytes.data(), inband_out, oscal);
                  aks::crypto::secure_zero(obytes.data(), inband_out);
                  return true;
                case acm::DataReply::kOther:
                  if (write) { out.ret = kIOReturnUnsupported; return true; }
                  if (inband_out < 4) { out.ret = kIOReturnNoSpace; return true; }
                  inband_out = 4;
                  obytes.assign(4, 0);
                  break;
              }
              break;
            }
            case 0x19:
              if (acm::absent_env_variable(inband.data(), inband.size())) {
                out.ret = kIOReturnNotFound;
                return true;
              }
              if (inband_out < 4) { out.ret = kIOReturnNoSpace; return true; }
              inband_out = 4;
              obytes.assign(4, 0);
              break;
            case 0x03: {
              if (!acm::device_owner_policy(inband.data(), inband.size())) {
                out.ret = kIOReturnUnsupported;
                return true;
              }
              if (inband_out < sizeof acm::kUnsatisfiedPasscode) { out.ret = kIOReturnNoSpace; return true; }
              inband_out = sizeof acm::kUnsatisfiedPasscode;
              obytes.assign(inband_out, 0);
              memcpy(obytes.data(), acm::kUnsatisfiedPasscode, inband_out);
              break;
            }
            case 0x0b: case 0x20: {
              const uint8_t cmd = static_cast<uint8_t>(inband[4]);
              const auto verdict = acm::verify_acl_constraint(inband.data(), inband.size(), cmd == 0x20);
              if (verdict == acm::AclVerdict::kInvalid) {
                ILOG(kMissing, "ACM command %#x: invalid ACL request (%zu bytes)", cmd, inband.size());
                out.ret = kIOReturnBadArgument;
                return true;
              }
              const uint32_t* words = acm::kUnsatisfiedPasscode;
              uint32_t bytes = static_cast<uint32_t>(sizeof acm::kUnsatisfiedPasscode);
              if (verdict == acm::AclVerdict::kSatisfied) {
                words = acm::kSatisfiedEmpty;
                bytes = static_cast<uint32_t>(sizeof acm::kSatisfiedEmpty);
              } else if (verdict == acm::AclVerdict::kUnsatisfiedDenied) {
                words = acm::kUnsatisfiedEmpty;
                bytes = static_cast<uint32_t>(sizeof acm::kUnsatisfiedEmpty);
              }
              if (inband_out < bytes) { out.ret = kIOReturnNoSpace; return true; }
              inband_out = bytes;
              obytes.assign(inband_out, 0);
              memcpy(obytes.data(), words, inband_out);
              break;
            }
            case 0x33: {
              uint32_t length = 0;
              if (!acm::sep_control(inband.data(), inband.size(), length)) {
                out.ret = kIOReturnBadArgument;
                return true;
              }
              ILOG(kMissing, "ACM SEPControl: %zu bytes in, %u data bytes out", inband.size(), length);
              if (inband_out < 4 + length) { out.ret = kIOReturnNoSpace; return true; }
              inband_out = 4 + length;
              obytes.assign(inband_out, 0);
              memcpy(obytes.data(), &length, 4);
              break;
            }
            default:
              out.ret = kIOReturnUnsupported;
              return true;
          }
        } else {
          out.ret = kIOReturnUnsupported;
          return true;
        }
      } else if (cls == "AppleMobileFileIntegrity") {
        if (selector == 11) {
          if (async || scalars.size() != 1 || !inband.empty() ||
              scalar_out != 0 || inband_out != 0 || ool_out != 0) {
            out.ret = kIOReturnBadArgument;
            return true;
          }
          const auto r = amfi::arm_security_boot_mode(scalars[0]);
          if (r == amfi::Result::kInvalid) { out.ret = kIOReturnBadArgument; return true; }
          if (r == amfi::Result::kPublishedUnsynced) {
            logf("ikernel: AMFI boot request updated but directory sync failed");
          } else if (r != amfi::Result::kOk) {
            logf("ikernel: AMFI arm security boot mode failed (errno %d)", errno);
            out.ret = kIOReturnError;
            return true;
          }
          ILOG(kMissing, "AMFI armed security boot mode %llu",
               static_cast<unsigned long long>(scalars[0]));
        } else if (selector == 16) {
          if (async || scalars.size() != 1 || !inband.empty() ||
              scalar_out != 0 || inband_out != 0 || ool_out != 0) {
            out.ret = kIOReturnBadArgument;
            return true;
          }
          if (amfi::complete_security_boot_mode(scalars[0]) != amfi::Result::kOk) {
            out.ret = kIOReturnBadArgument;
            return true;
          }
          ILOG(kMissing, "AMFI completed security boot mode %llu",
               static_cast<unsigned long long>(scalars[0]));
        }
      } else if (!accepting(cls)) {
        out.ret = kIOReturnUnsupported;
        return true;
      }
      method_reply(obytes.data(), inband_out, oscal);
      return true;
    }
    default:
      ILOG(kMissing, "IOKit routine %u on kobject %d", rq.id, static_cast<int>(kind));
      return false;
  }
  (void)kIOReturnUnsupported;
  (void)kIOReturnNoDevice;
}

void set_serial(const char* serial) {
  Hold hold(g_load_lock);
  if (!serial || !serial[0]) {
    g_serial_override[0] = '\0';
  } else {
    snprintf(g_serial_override, sizeof g_serial_override, "%s", serial);
  }
  if (g_loaded.load(std::memory_order_acquire)) configure_platform();
}

void init() {
  g_acm = shm::make<AcmState>();
  g_latest_motion = shm::make<LatestMotion>();
  g_latest_compass_motion = shm::make<LatestCompassMotion>();
  if (identity::vision()) {
    g_shared_front = new (shm::alloc(sizeof(std::atomic<uint32_t>))) std::atomic<uint32_t>(0);
    hostlink::share_scanout(shared_front_lock, front_unlock);
  }
}

}
