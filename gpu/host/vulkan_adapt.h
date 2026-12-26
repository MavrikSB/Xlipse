// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan.h>

PFN_vkGetInstanceProcAddr vulkan_adapt(PFN_vkGetInstanceProcAddr next);
