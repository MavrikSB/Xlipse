// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../kernel/network_link.h"

using idroid::trap::NetworkLink;
static_assert(NetworkLink{1}.routed() && !NetworkLink{1}.wifi());
static_assert(NetworkLink{1}.functional() == 3);
static_assert(NetworkLink{0x1706}.index() == 23);
static_assert(!NetworkLink{0x1706}.routed() && NetworkLink{0x1706}.wifi());
static_assert(NetworkLink{0x1707}.functional() == 3);
static_assert(NetworkLink{0x170d}.functional() == 5);
static_assert(NetworkLink{0x1715}.functional() == 2);
static_assert(NetworkLink{0x1705}.functional() == 0);
static_assert(NetworkLink{0xffffff05}.index() == 0xffffff);
