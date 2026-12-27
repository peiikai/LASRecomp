// Drivers below Vulkan 1.3 (Android): the backend runs on any from 1.1 on, and on 1.0 with VK_KHR_maintenance1 (the
// game's viewports have a negative height). What it uses of 1.2 and 1.3 comes from extensions where the driver has them: their
// functions take the core names' place (device.c compat_aliases) and their structures are the same. None is needed:
// - dynamic rendering: without it, Vulkan 1.0's render passes and framebuffers (vk_render_pass.h)
// - synchronization2: without it, Vulkan 1.0's barriers and submissions (vk_sync1.h)
// - timeline semaphores: without them, a fence for each submission (vk_timeline.h)
// - extended dynamic state 1 and 2: without both, each pipeline has those states (vk_fixed_state.h)
// - mirror clamp to edge: without it, mirrored repeat (textures.c vk_sampler)
// - demote: without it, a discard ends the pixel (vk_compat_demote)
// - maintenance4: only the 1.3 shaders use it (SPIR-V 1.6: LocalSizeId; older SPIR-V has LocalSize)
// - 1.1's queries: without VK_KHR_get_physical_device_properties2 too, 1.0's (vk_query1.h)
// - 1.1's subgroups: without them, derivatives in fragment shaders (exec.c maxwell_glsl_no_subgroup)
// - 8 / 16-bit storage and scalar layout: no shader declares them
// From mamcjr's LASRecompAndroid (MIT), after LASRecomp-Android-Plus by Nycolazs (MIT).
#pragma once
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

static inline bool vk_compat_has(const VkExtensionProperties *e, uint32_t n, const char *name) {
    for (uint32_t i = 0; i < n; i++) if (!strcmp(e[i].extensionName, name)) return true;
    return false;
}

// Can the backend run on a device of this version and these extensions?
static inline bool vk_compat_usable(uint32_t api, const VkExtensionProperties *e, uint32_t n) {
    return api >= VK_API_VERSION_1_1 || vk_compat_has(e, n, VK_KHR_MAINTENANCE_1_EXTENSION_NAME);
}

// The extensions the backend can use on a Vulkan 1.0 device: those that need nothing of 1.1 (dynamic rendering, the heap
// imports and the pipeline binaries do), or only VK_KHR_get_physical_device_properties2 (props2: the instance has it).
// Leaves only these in e; their number.
static inline uint32_t vk_compat_ext10(VkExtensionProperties *e, uint32_t n, bool props2) {
    static const struct { const char *name; bool props2; } ok[] = {
        {VK_KHR_SWAPCHAIN_EXTENSION_NAME, false},
        {VK_KHR_MAINTENANCE_1_EXTENSION_NAME, false},
        {VK_KHR_SAMPLER_MIRROR_CLAMP_TO_EDGE_EXTENSION_NAME, false},
        {VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME, false},
        {VK_EXT_SHADER_STENCIL_EXPORT_EXTENSION_NAME, false},
        {VK_EXT_PIPELINE_CREATION_FEEDBACK_EXTENSION_NAME, false},
        {VK_KHR_DRIVER_PROPERTIES_EXTENSION_NAME, true},
        {VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME, true},
        {VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME, true},
        {VK_EXT_EXTENDED_DYNAMIC_STATE_EXTENSION_NAME, true},
        {VK_EXT_EXTENDED_DYNAMIC_STATE_2_EXTENSION_NAME, true},
        {VK_EXT_SHADER_DEMOTE_TO_HELPER_INVOCATION_EXTENSION_NAME, true},
        {VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME, true},
        {VK_EXT_VERTEX_ATTRIBUTE_DIVISOR_EXTENSION_NAME, true},
        {VK_EXT_VERTEX_INPUT_DYNAMIC_STATE_EXTENSION_NAME, true},
        {VK_EXT_DEVICE_FAULT_EXTENSION_NAME, true},
        {VK_EXT_MEMORY_BUDGET_EXTENSION_NAME, true},
        {VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME, true},
    };
    uint32_t k = 0;
    for (uint32_t i = 0; i < n; i++)
        for (size_t j = 0; j < sizeof ok / sizeof *ok; j++)
            if ((props2 || !ok[j].props2) && !strcmp(e[i].extensionName, ok[j].name)) { e[k++] = e[i]; break; }
    return k;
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
