// SPDX-License-Identifier: GPL-3.0-or-later

#include <dlfcn.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>
#include <unistd.h>

#include <adrenotools/driver.h>

#include "vulkan_adapt.h"
#include "vulkan_shim.h"

static PFN_vkGetInstanceProcAddr target;
static PFN_vkGetPhysicalDeviceProperties2 real_get_props2;
static PFN_vkCreateDevice real_create_device;
static PFN_vkEnumerateDeviceExtensionProperties real_enum_device_ext;
static int require_panvk;
static pthread_once_t once = PTHREAD_ONCE_INIT;


static VkResult VKAPI_CALL shim_enumerate_device_extension_properties(
    VkPhysicalDevice pd, const char* layer, uint32_t* n, VkExtensionProperties* out) {
    if (!real_enum_device_ext) return VK_ERROR_INITIALIZATION_FAILED;
    if (layer) return real_enum_device_ext(pd, layer, n, out);
    uint32_t total = 0;
    VkResult r = real_enum_device_ext(pd, layer, &total, NULL);
    if (r != VK_SUCCESS) return r;
    VkExtensionProperties* tmp =
        total ? (VkExtensionProperties*)malloc(total * sizeof(*tmp)) : NULL;
    if (total && !tmp) return VK_ERROR_OUT_OF_HOST_MEMORY;
    uint32_t got = total;
    if (tmp) r = real_enum_device_ext(pd, layer, &got, tmp);
    if (r != VK_SUCCESS && r != VK_INCOMPLETE) {
        free(tmp);
        return r;
    }
    uint32_t filtered = 0;
    for (uint32_t i = 0; i < got; i++)
        if (!is_hidden_extension(tmp[i].extensionName)) filtered++;
    if (!out) {
        *n = filtered;
    } else {
        uint32_t cap = *n, k = 0;
        for (uint32_t i = 0; i < got; i++) {
            if (is_hidden_extension(tmp[i].extensionName)) continue;
            if (k < cap) out[k] = tmp[i];
            k++;
        }
        *n = k < cap ? k : cap;
        r = filtered > cap ? VK_INCOMPLETE : VK_SUCCESS;
    }
    free(tmp);
    return r;
}

#if defined(__LP64__)
typedef void* (*MapperGetInstanceFn)(void);
typedef int32_t (*MapperGetModifierFn)(void* instance, const void* handle, uint64_t* modifier);

static pthread_once_t gralloc_once = PTHREAD_ONCE_INIT;
static MapperGetModifierFn gralloc_get_modifier;
static MapperGetInstanceFn gralloc_get_instance;
static void** gralloc_instance_ptr;

static void init_gralloc_modifier(void) {
    void* libui = dlopen("libui.so", RTLD_NOW);
    if (!libui) libui = dlopen("/system/lib64/libui.so", RTLD_NOW);
    if (!libui) return;
    gralloc_get_modifier = (MapperGetModifierFn)dlsym(
        libui, "_ZN7android19GraphicBufferMapper22getPixelFormatModifierEPK13native_handlePm");
    gralloc_get_instance = (MapperGetInstanceFn)dlsym(
        libui, "_ZN7android9SingletonINS_19GraphicBufferMapperEE11getInstanceEv");
    gralloc_instance_ptr = (void**)dlsym(
        libui, "_ZN7android9SingletonINS_19GraphicBufferMapperEE9sInstanceE");
    if (!gralloc_get_modifier || (!gralloc_get_instance && !gralloc_instance_ptr)) {
        gralloc_get_modifier = NULL;
        gralloc_get_instance = NULL;
        gralloc_instance_ptr = NULL;
        dlclose(libui);
    }
}

static int query_gralloc_modifier(const void* handle, uint64_t* modifier) {
    if (!handle || !modifier) return -1;
    pthread_once(&gralloc_once, init_gralloc_modifier);
    if (!gralloc_get_modifier) return -1;
    void* inst = gralloc_get_instance ? gralloc_get_instance()
                                      : (gralloc_instance_ptr ? *gralloc_instance_ptr : NULL);
    if (!inst) return -1;
    return gralloc_get_modifier(inst, handle, modifier) == 0 ? 0 : -1;
}

__attribute__((constructor)) static void publish_gralloc_modifier(void) {
    char spec[64];
    snprintf(spec, sizeof spec, "%ld:%llx", (long)getpid(),
             (unsigned long long)(uintptr_t)&query_gralloc_modifier);
    setenv("MESA_ANDROID_GRALLOC_MODIFIER_FN", spec, 1);
}
#endif

static void open_loader(void) {
    const char* dir = getenv("IDROID_VULKAN_DRIVER_DIR");
    const char* hooks = getenv("IDROID_VULKAN_HOOK_DIR");
    const char* name = getenv("IDROID_VULKAN_DRIVER_NAME");
    if (!name) name = "libvulkan_freedreno.so";
    require_panvk = strcmp(name, "libvulkan_panfrost.so") == 0;
    load_hidden_extensions(require_panvk);
    void* loader = NULL;
    if (dir && hooks)
        loader = adrenotools_open_libvulkan(RTLD_NOW, ADRENOTOOLS_DRIVER_CUSTOM, NULL, hooks, dir,
                                            name, NULL, NULL);
    if (loader) {
        fprintf(stderr, "libidroid_vulkan: the driver %s%s\n", dir, name);
    } else {
        if (dir) fprintf(stderr, "libidroid_vulkan: no driver %s%s: the system's\n", dir, name);
        loader = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    }
    if (loader) target = (PFN_vkGetInstanceProcAddr)dlsym(loader, "vkGetInstanceProcAddr");
    if (target) target = vulkan_adapt(target);
}

static VkResult VKAPI_CALL verify_panvk_create_device(VkPhysicalDevice phys,
                                                      const VkDeviceCreateInfo* info,
                                                      const VkAllocationCallbacks* alloc,
                                                      VkDevice* dev) {
    if (!real_get_props2) return VK_ERROR_INCOMPATIBLE_DRIVER;
    VkPhysicalDeviceDriverProperties drv = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES,
    };
    VkPhysicalDeviceProperties2 props = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
        .pNext = &drv,
    };
    real_get_props2(phys, &props);
    if (drv.driverID != VK_DRIVER_ID_MESA_PANVK) {
        fprintf(stderr,
                "libidroid_vulkan: expected Mesa PanVK, got driverID %u (%s); refusing\n",
                (unsigned)drv.driverID, props.properties.deviceName);
        return VK_ERROR_INCOMPATIBLE_DRIVER;
    }
    return real_create_device(phys, info, alloc, dev);
}

__attribute__((visibility("default"))) PFN_vkVoidFunction VKAPI_CALL
vkGetInstanceProcAddr(VkInstance instance, const char* name) {
    pthread_once(&once, open_loader);
    if (!target) return NULL;
    PFN_vkVoidFunction fn = target(instance, name);
    if (hidden_extension_count > 0 && fn && name &&
        strcmp(name, "vkEnumerateDeviceExtensionProperties") == 0) {
        real_enum_device_ext = (PFN_vkEnumerateDeviceExtensionProperties)fn;
        return (PFN_vkVoidFunction)shim_enumerate_device_extension_properties;
    }
    if (require_panvk && fn && name && strcmp(name, "vkCreateDevice") == 0) {
        real_create_device = (PFN_vkCreateDevice)fn;
        real_get_props2 =
            (PFN_vkGetPhysicalDeviceProperties2)target(instance, "vkGetPhysicalDeviceProperties2");
        return (PFN_vkVoidFunction)verify_panvk_create_device;
    }
    return fn;
}
