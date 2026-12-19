// Drivers below Vulkan 1.3 (Android): what the backend uses of 1.2 and 1.3, as extensions. A 1.1 or 1.2 driver with all
// of them runs the same code as a 1.3 one: their functions take the core names' place (device.c compat_aliases) and
// their structures are the same. Not asked for:
// - synchronization2: used when the driver has it, else Vulkan 1.0's barriers and submissions (vk_sync1.h)
// - demote: used when the driver has it (vk_compat_demote)
// - maintenance4: only the 1.3 shaders use it (SPIR-V 1.6: LocalSizeId; older SPIR-V has LocalSize)
// - 8 / 16-bit storage and scalar layout: no shader declares them
// From mamcjr's LASRecompAndroid (MIT), after LASRecomp-Android-Plus by Nycolazs (MIT).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VK_COMPAT_API_MIN VK_API_VERSION_1_1

static const struct { const char *name; uint32_t core; } VK_COMPAT_EXT[] = {  // core: the version that includes it
    {VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME, VK_API_VERSION_1_3},
    {VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME, VK_API_VERSION_1_2},  // (dynamic rendering needs this one and the next)
    {VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME, VK_API_VERSION_1_2},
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

// GLSL's discard is a demote in the 1.3 shaders (SPIR-V 1.6): the pixel stays as a helper, and its neighbours' derivatives
// and quad swaps stay defined. In older SPIR-V it is OpKill, and they don't (the dark line around decals, #1022). This is
// src with its discards written as demotes (VK_EXT_shader_demote_to_helper_invocation), malloc'd; NULL: it has none.
static inline char *vk_compat_demote(const char *src) {
    static const char head[] = "#extension GL_EXT_demote_to_helper_invocation : require\n#define discard demote\n";
    const char *nl = strchr(src, '\n');  // (the first line is #version, which has to stay first)
    if (!nl || !strstr(nl, "discard")) return NULL;
    size_t line = (size_t)(nl + 1 - src), n = strlen(src);
    char *out = malloc(n + sizeof head);
    if (!out) return NULL;
    memcpy(out, src, line);
    memcpy(out + line, head, sizeof head - 1);
    memcpy(out + line + sizeof head - 1, src + line, n - line + 1);
    return out;
}
