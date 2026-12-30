// Drivers below Vulkan 1.3 on Android (runtime/nvn/vulkan/vk_compat.h), without a GPU: the extensions a 1.0 one can be used
// with, and the discards of the shaders.
// clang -std=gnu11 -O1 tools/test_vk_compat.c -o build/test-vk-compat && build/test-vk-compat   (needs the Vulkan headers)
#include <stdint.h>
#include <stdio.h>
#include <vulkan/vulkan_core.h>
#include "../runtime/nvn/vulkan/vk_compat.h"

static int checks, failed;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("FAILED line %d: %s\n", __LINE__, #c); } } while (0)

static uint32_t list(VkExtensionProperties *e, const char *const *names) {
    uint32_t n = 0;
    for (; names[n]; n++) snprintf(e[n].extensionName, sizeof e[n].extensionName, "%s", names[n]);
    return n;
}

int main(void) {
    VkExtensionProperties e[16] = {0};
    // 1.1 and up: any driver; 1.0: with VK_KHR_maintenance1
    uint32_t n = list(e, (const char *const[]){"VK_KHR_swapchain", "VK_KHR_maintenance2", NULL});
    CHECK(vk_compat_usable(VK_API_VERSION_1_3, NULL, 0) && vk_compat_usable(VK_API_VERSION_1_1, NULL, 0));
    CHECK(!vk_compat_usable(VK_API_VERSION_1_0, NULL, 0) && !vk_compat_usable(VK_API_VERSION_1_0, e, n));
    CHECK(!vk_compat_usable(VK_MAKE_API_VERSION(0, 1, 0, 66), e, n));  // (a patch number is no 1.1)
    n = list(e, (const char *const[]){"VK_KHR_swapchain", "VK_KHR_maintenance1", NULL});
    CHECK(vk_compat_usable(VK_API_VERSION_1_0, e, n));
    // on 1.0, what needs 1.1 is left out; without VK_KHR_get_physical_device_properties2, what needs that too
    static const char *const all[] = {"VK_KHR_swapchain", "VK_KHR_dynamic_rendering", "VK_KHR_maintenance1", "VK_EXT_external_memory_host",
        "VK_KHR_timeline_semaphore", "VK_KHR_image_format_list", "VK_KHR_pipeline_binary", "VK_EXT_memory_budget", NULL};
    n = vk_compat_ext10(e, list(e, all), true);
    CHECK(n == 5 && !strcmp(e[0].extensionName, all[0]) && !strcmp(e[1].extensionName, all[2]) && !strcmp(e[2].extensionName, all[4]));
    CHECK(vk_compat_has(e, n, "VK_EXT_memory_budget") && !vk_compat_has(e, n, "VK_KHR_dynamic_rendering"));
    n = vk_compat_ext10(e, list(e, all), false);
    CHECK(n == 3 && vk_compat_has(e, n, "VK_KHR_image_format_list") && !vk_compat_has(e, n, "VK_KHR_timeline_semaphore"));
    CHECK(vk_compat_ext10(e, 0, true) == 0);
    // discard as a demote: the directives go after #version, the rest stays as it was; no discard, no change
    char *d = vk_compat_demote("#version 460\nvoid main() { discard; }\n");
    CHECK(d && !strcmp(d, "#version 460\n#extension GL_EXT_demote_to_helper_invocation : require\n#define discard demote\n"
                          "void main() { discard; }\n"));
    free(d);
    CHECK(!vk_compat_demote("#version 460\nvoid main() {}\n"));
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
