// Drivers below Vulkan 1.3 (Android): the backend runs on any from 1.1 on. What it uses of 1.2 and 1.3 comes from
// extensions where the driver has them: their functions take the core names' place (device.c compat_aliases) and their
// structures are the same. None of them is needed:
// - dynamic rendering: without it, Vulkan 1.0's render passes and framebuffers (vk_render_pass.h)
// - synchronization2: without it, Vulkan 1.0's barriers and submissions (vk_sync1.h)
// - timeline semaphores: without them, a fence for each submission (vk_timeline.h)
// - extended dynamic state 1 and 2: without both, each pipeline has those states (vk_fixed_state.h)
// - mirror clamp to edge: without it, mirrored repeat (textures.c vk_sampler)
// - demote: without it, a discard ends the pixel (vk_compat_demote)
// - maintenance4: only the 1.3 shaders use it (SPIR-V 1.6: LocalSizeId; older SPIR-V has LocalSize)
// - 8 / 16-bit storage and scalar layout: no shader declares them
// From mamcjr's LASRecompAndroid (MIT), after LASRecomp-Android-Plus by Nycolazs (MIT).
#pragma once
#include <stdlib.h>
#include <string.h>

#define VK_COMPAT_API_MIN VK_API_VERSION_1_1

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
