// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "../guest/installer/adhoc_sign.h"
#include "codesign_parse.h"

namespace idroid::trap::codesign_parse {

inline bool add_der_entitlements(ParsedSig* s, size_t room = SIZE_MAX) {
  if (!s || !s->ents || s->ents_len <= 8 || s->der) return false;
  struct AdhocPlistVal* dict = nullptr;
  if (!adhoc_plist_parse_xml(s->ents + 8, s->ents_len - 8, &dict)) return false;
  adhoc_plist_sort(dict);
  uint8_t *xml = nullptr, *der = nullptr;
  size_t xml_len = 0, der_len = 0;
  const bool emitted = adhoc_plist_emit(dict, &xml, &xml_len, &der, &der_len);
  adhoc_plist_free(dict);
  free(xml);
  if (!emitted) return false;
  auto kept = [](size_t n) { return (n + 7u) & ~size_t{7}; };
  uint8_t* blob = nullptr;
  if (der_len <= kMaxSigBytes - 8 && kept(s->ents_len) <= room && kept(8 + der_len) <= room - kept(s->ents_len))
    blob = static_cast<uint8_t*>(malloc(8 + der_len));
  if (blob) {
    const uint32_t len = static_cast<uint32_t>(8 + der_len);
    const uint8_t head[8] = {0xfa, 0xde, 0x71, 0x72, static_cast<uint8_t>(len >> 24),
                             static_cast<uint8_t>(len >> 16), static_cast<uint8_t>(len >> 8),
                             static_cast<uint8_t>(len)};
    memcpy(blob, head, 8);
    memcpy(blob + 8, der, der_len);
    s->der = blob;
    s->der_len = len;
  }
  free(der);
  return blob != nullptr;
}

}
