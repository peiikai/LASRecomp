// Drivers below Vulkan 1.3 (Android): what the backend uses of 1.2 and 1.3, as extensions. A 1.1 or 1.2 driver with all
// of them runs the same code as a 1.3 one: their functions take the core names' place (device.c compat_aliases) and
// their structures are the same. Not asked for: maintenance4 and demote, which only the 1.3 shaders use (SPIR-V 1.6,
// shaders.c: LocalSizeId, and GLSL's discard as a demote; older SPIR-V has LocalSize, and discard is OpKill, after which
// the neighbouring pixels' derivatives are undefined), and 8 / 16-bit storage and scalar layout (no shader declares them).
// From mamcjr's LASRecompAndroid (MIT), after LASRecomp-Android-Plus by Nycolazs (MIT).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define VK_COMPAT_API_MIN VK_API_VERSION_1_1

static const struct { const char *name; uint32_t core; } VK_COMPAT_EXT[] = {  // core: the version that includes it
    {VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME, VK_API_VERSION_1_3},
    {VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME, VK_API_VERSION_1_2},  // (dynamic rendering needs this one and the next)
    {VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME, VK_API_VERSION_1_2},
    {VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME, VK_API_VERSION_1_3},
    {VK_EXT_EXTENDED_DYNAMIC_STATE_EXTENSION_NAME, VK_API_VERSION_1_3},
    {VK_EXT_EXTENDED_DYNAMIC_STATE_2_EXTENSION_NAME, VK_API_VERSION_1_3},
    {VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME, VK_API_VERSION_1_2},
    {VK_KHR_SAMPLER_MIRROR_CLAMP_TO_EDGE_EXTENSION_NAME, VK_API_VERSION_1_2},
};
#define VK_COMPAT_EXT_N (sizeof VK_COMPAT_EXT / sizeof *VK_COMPAT_EXT)

// Whether a device of version api with these extensions can run the backend. If not, missing gets the names of the
// extensions it lacks ("" when its version alone is too old).
static inline bool vk_compat_ok(uint32_t api, const VkExtensionProperties *e, uint32_t n, char *missing, size_t size) {
    if (size) missing[0] = 0;
    if (api < VK_COMPAT_API_MIN) return false;
    bool ok = true;
    for (size_t i = 0; i < VK_COMPAT_EXT_N; i++) {
        if (api >= VK_COMPAT_EXT[i].core) continue;
        bool have = false;
        for (uint32_t j = 0; j < n && !have; j++) have = !strcmp(e[j].extensionName, VK_COMPAT_EXT[i].name);
        if (have) continue;
        ok = false;
        size_t at = size ? strlen(missing) : 0;
        if (size) snprintf(missing + at, size - at, "%s%s", at ? ", " : "", VK_COMPAT_EXT[i].name);
    }
    return ok;
}
