// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "aks_crypto.h"

namespace idroid::acm {

constexpr size_t kHeaderSize = 8;
constexpr size_t kContextIdSize = 16;
constexpr size_t kPrefixSize = kHeaderSize + kContextIdSize;

constexpr size_t kSeedSize = 32;
enum class DataReply { kOther, kInvalid, kMissing, kNoSpace, kRandomError, kOk };

class SharedContexts {
  struct Entry {
    int32_t owner;
    uint8_t id[kContextIdSize];
    bool exported;
    bool ready;
    uint8_t empty_types;
    uint8_t bytes[kSeedSize];
  };
  Entry slots[1024]{};

  Entry* find(const void* id) {
    for (auto& e : slots)
      if (e.owner && !memcmp(e.id, id, kContextIdSize)) return &e;
    return nullptr;
  }
  static void clear(Entry& e) {
    aks::crypto::secure_zero(&e, sizeof e);
  }

 public:
  bool create(const uint8_t* id, int32_t owner) {
    static constexpr uint8_t zero[kContextIdSize]{};
    if (owner <= 0 || !memcmp(id, zero, sizeof zero) || find(id)) return false;
    for (auto& e : slots) {
      if (e.owner) continue;
      clear(e);
      memcpy(e.id, id, kContextIdSize);
      e.owner = owner;
      return true;
    }
    return false;
  }
  void release(int32_t owner) {
    for (auto& e : slots)
      if (e.owner == owner) clear(e);
  }
  void remove(const char* request, size_t size, int32_t owner) {
    if (size != kPrefixSize) return;
    auto* e = find(request + kHeaderSize);
    if (e && e->owner == owner) clear(*e);
  }
  bool export_id(const char* request, size_t size, int32_t owner) {
    if (size != kPrefixSize) return false;
    auto* e = find(request + kHeaderSize);
    if (!e || e->owner != owner) return false;
    e->exported = true;
    return true;
  }

  DataReply set_empty(const char* request, size_t size, int32_t owner) {
    if (size < kPrefixSize + 12) return DataReply::kInvalid;
    uint32_t type, length, params;
    memcpy(&type, request + kPrefixSize, 4);
    memcpy(&length, request + kPrefixSize + 4, 4);
    if (length > size - kPrefixSize - 12) return DataReply::kInvalid;
    memcpy(&params, request + kPrefixSize + 8 + length, 4);
    if ((type != 5 && type != 7) || length || params) return DataReply::kOther;
    if (size != kPrefixSize + 12) return DataReply::kInvalid;
    auto* e = find(request + kHeaderSize);
    if (!e || e->owner != owner) return DataReply::kMissing;
    e->empty_types |= 1u << type;
    return DataReply::kOk;
  }

  DataReply read(const char* request, size_t size, uint8_t* out, uint32_t& capacity,
                 bool (*random)(uint8_t*, size_t), int32_t reader) {
    if (size == kHeaderSize) return DataReply::kOther;
    if (size < kPrefixSize + 4) return DataReply::kInvalid;
    uint32_t type;
    memcpy(&type, request + kPrefixSize, 4);
    if (type != 13 && type != 5 && type != 7) return DataReply::kOther;
    if (size != kPrefixSize + 9 || static_cast<uint8_t>(request[kPrefixSize + 4]) > 1 ||
        memcmp(request + kPrefixSize + 5, "\0\0\0\0", 4))
      return DataReply::kInvalid;
    auto* e = find(request + kHeaderSize);
    if (!e || (e->owner != reader && !e->exported)) return DataReply::kMissing;
    if (type != 13 && !(e->empty_types & (1u << type))) return DataReply::kMissing;
    const uint32_t bytes = type == 13 ? static_cast<uint32_t>(kSeedSize) : 0;
    const bool length = request[kPrefixSize + 4] != 0;
    const uint32_t need = length ? 4 : bytes;
    if (capacity < need) return DataReply::kNoSpace;
    if (length) {
      memcpy(out, &bytes, 4);
    } else if (bytes) {
      if (!e->ready && !random(e->bytes, kSeedSize)) {
        aks::crypto::secure_zero(e->bytes, kSeedSize);
        return DataReply::kRandomError;
      }
      e->ready = true;
      memcpy(out, e->bytes, kSeedSize);
    }
    capacity = need;
    return DataReply::kOk;
  }
};

constexpr uint32_t kRatchetStateSize = 0x200;

constexpr uint32_t kUnsatisfiedPasscode[] = {0, 1, 1, 1, 4, 0};

constexpr uint32_t kSatisfiedEmpty[] = {1, 6, 2, 1, 0};

constexpr uint32_t kUnsatisfiedEmpty[] = {0, 6, 1, 1, 0};

inline bool external_form_request(const void* request, size_t size, bool& non_zero) {
  if (!request || size != kPrefixSize) return false;
  const auto* id = static_cast<const uint8_t*>(request) + kHeaderSize;
  uint8_t acc = 0;
  for (size_t i = 0; i < kContextIdSize; ++i) acc |= id[i];
  non_zero = acc != 0;
  return true;
}

enum class AclVerdict {
  kInvalid,
  kSatisfied,
  kUnsatisfiedPasscode,
  kUnsatisfiedDenied,
};

inline bool exact_der_tlv(const uint8_t* data, size_t len, uint8_t expected_tag) {
  if (!data || len < 2 || data[0] != expected_tag) return false;
  size_t off = 2;
  size_t body = data[1];
  if (body & 0x80) {
    const size_t n = body & 0x7f;
    if (n == 0 || n > 4 || len < 2 + n) return false;
    if (data[2] == 0) return false;
    body = 0;
    for (size_t i = 0; i < n; ++i) body = (body << 8) | data[2 + i];
    if (body < 0x80) return false;
    off = 2 + n;
  }
  return len - off == body;
}

inline AclVerdict verify_acl_constraint(const void* request, size_t size, bool has_operation) {
  if (!request || size < kPrefixSize) return AclVerdict::kInvalid;
  const auto* in = static_cast<const uint8_t*>(request);
  size_t at = kPrefixSize;
  auto word = [&](uint32_t& v) {
    if (size - at < 4) return false;
    memcpy(&v, in + at, 4);
    at += 4;
    return true;
  };

  uint32_t constraint_len = 0;
  if (!word(constraint_len) || constraint_len == 0 || constraint_len > size - at)
    return AclVerdict::kInvalid;
  const uint8_t* constraint = in + at;
  at += constraint_len;

  if (has_operation) {
    uint32_t op_len = 0;
    if (!word(op_len) || op_len > size - at) return AclVerdict::kInvalid;
    at += op_len;
  }

  if (size - at < 5) return AclVerdict::kInvalid;
  at += 5;

  uint32_t params = 0;
  if (!word(params)) return AclVerdict::kInvalid;
  for (uint32_t i = 0; i < params; ++i) {
    uint32_t type = 0, bytes = 0;
    if (!word(type) || !word(bytes) || bytes > size - at) return AclVerdict::kInvalid;
    at += bytes;
  }
  if (at != size) return AclVerdict::kInvalid;

  if (constraint_len == 3 && constraint[0] == 0x01 && constraint[1] == 0x01) {
    if (constraint[2] == 0xff || constraint[2] == 0x01) return AclVerdict::kSatisfied;
    if (constraint[2] == 0x00) return AclVerdict::kUnsatisfiedDenied;
    return AclVerdict::kInvalid;
  }
  if (exact_der_tlv(constraint, constraint_len, 0x31)) return AclVerdict::kUnsatisfiedPasscode;
  return AclVerdict::kInvalid;
}

inline bool device_owner_policy(const void* request, size_t size) {
  constexpr size_t kName = 8 + 16;
  constexpr char kPrefix[] = "DeviceOwnerAuthentication";
  if (size <= kName) return false;
  const auto* name = static_cast<const char*>(request) + kName;
  return memchr(name, 0, size - kName) && !strncmp(name, kPrefix, sizeof kPrefix - 1);
}

inline bool absent_env_variable(const void* request, size_t size) {
  if (size < 8 + 4) return false;
  uint32_t id = 0;
  memcpy(&id, static_cast<const uint8_t*>(request) + 8, 4);
  return id == 16 || id == 20;
}

inline bool sep_control(const void* request, size_t size, uint32_t& length) {
  const auto* in = static_cast<const uint8_t*>(request);
  size_t at = 8 + 16;
  auto word = [&](uint32_t& v) {
    if (size < 4 || at > size - 4) return false;
    memcpy(&v, in + at, 4);
    at += 4;
    return true;
  };
  uint32_t parameters = 0, input = 0;
  if (!word(parameters)) return false;
  for (uint32_t i = 0; i < parameters; ++i) {
    uint32_t type = 0, bytes = 0;
    if (!word(type) || !word(bytes) || bytes > size - at) return false;
    at += bytes;
  }
  if (!word(input) || input > size - at) return false;
  length = 0;
  if (input == 12) {
    uint32_t code = 0, operation = 0;
    if (!word(code) || !word(operation)) return false;
    if (code == 1 && operation == 2) length = kRatchetStateSize;
  }
  return true;
}

}
