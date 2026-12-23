// SPDX-License-Identifier: GPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../../gpu/host/vulkan_shim.h"

static const char* const feedback_layout = "VK_EXT_attachment_feedback_loop_layout";
static const char* const feedback_dynamic = "VK_EXT_attachment_feedback_loop_dynamic_state";

static void reset_filter(void) {
    unsetenv("IDROID_VULKAN_HIDE_EXTENSIONS");
    unsetenv("IDROID_VULKAN_HIDE_FEEDBACK_LOOP");
    hidden_extension_count = 0;
}

static void custom_list(int count, size_t first, char* out, size_t cap) {
    out[0] = '\0';
    size_t used = 0;
    for (int i = 0; i < count; i++) {
        int n = snprintf(out + used, cap - used, "%sVK_TEST_custom_extension_%02d",
                         i ? "," : "", (int)(first + (size_t)i));
        assert(n > 0);
        used += (size_t)n;
        assert(used < cap);
    }
}

int main(void) {
    char list[4096];


    reset_filter();
    setenv("IDROID_VULKAN_HIDE_FEEDBACK_LOOP", "1", 1);
    custom_list(16, 0, list, sizeof list);
    setenv("IDROID_VULKAN_HIDE_EXTENSIONS", list, 1);
    load_hidden_extensions(1);
    assert(hidden_extension_count == HIDDEN_EXTENSION_MAX);
    assert(is_hidden_extension(feedback_layout));
    assert(is_hidden_extension(feedback_dynamic));
    assert(is_hidden_extension("VK_TEST_custom_extension_00"));
    assert(is_hidden_extension("VK_TEST_custom_extension_13"));
    assert(!is_hidden_extension("VK_TEST_custom_extension_14"));
    assert(!is_hidden_extension("VK_TEST_custom_extension_15"));


    reset_filter();
    setenv("IDROID_VULKAN_HIDE_FEEDBACK_LOOP", "1", 1);
    custom_list(15, 0, list, sizeof list);
    setenv("IDROID_VULKAN_HIDE_EXTENSIONS", list, 1);
    load_hidden_extensions(1);
    assert(hidden_extension_count == HIDDEN_EXTENSION_MAX);
    assert(is_hidden_extension(feedback_layout));
    assert(is_hidden_extension(feedback_dynamic));
    assert(is_hidden_extension("VK_TEST_custom_extension_13"));
    assert(!is_hidden_extension("VK_TEST_custom_extension_14"));


    reset_filter();
    setenv("IDROID_VULKAN_HIDE_FEEDBACK_LOOP", "0", 1);
    setenv("IDROID_VULKAN_HIDE_EXTENSIONS", " VK_TEST_one , VK_TEST_two ", 1);
    load_hidden_extensions(1);
    assert(hidden_extension_count == 2);
    assert(is_hidden_extension("VK_TEST_one"));
    assert(is_hidden_extension("VK_TEST_two"));
    assert(!is_hidden_extension(feedback_layout));
    assert(!is_hidden_extension(feedback_dynamic));


    reset_filter();
    setenv("IDROID_VULKAN_HIDE_FEEDBACK_LOOP", "0", 1);
    custom_list(16, 0, list, sizeof list);
    setenv("IDROID_VULKAN_HIDE_EXTENSIONS", list, 1);
    load_hidden_extensions(1);
    assert(hidden_extension_count == HIDDEN_EXTENSION_MAX);
    assert(!is_hidden_extension(feedback_layout));
    assert(is_hidden_extension("VK_TEST_custom_extension_15"));


    reset_filter();
    setenv("IDROID_VULKAN_HIDE_FEEDBACK_LOOP", "1", 1);
    setenv("IDROID_VULKAN_HIDE_EXTENSIONS", "VK_EXT_attachment_feedback_loop_layout,VK_TEST_x", 1);
    load_hidden_extensions(1);
    assert(hidden_extension_count == 3);
    assert(is_hidden_extension(feedback_layout));
    assert(is_hidden_extension(feedback_dynamic));
    assert(is_hidden_extension("VK_TEST_x"));

    reset_filter();
    return 0;
}
