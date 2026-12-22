// Where the constant stream of unbound vertex attributes goes (exec.c ZERO_BINDING, VtxLayout.zero_slot). Binding 16
// is past the last binding of a driver that allows only 16 (maxVertexInputBindings, the Vulkan minimum), which the spec
// doesn't allow (VUID-VkVertexInputBindingDescription-binding-00618): MaliSX2 0.7.0 (Arm r44p1) on a Mali-G68 reports
// 16, and draws Mabe Village's phone booth wrong with a binding there (black table and vines, stray triangles). There
// the stream takes the highest binding the draw's own streams leave free. Arm's r32p1 on the same phone allows 32. No
// GPU here: tools/test_vk_zero_binding.c.
#ifndef VK_ZERO_BINDING_H
#define VK_ZERO_BINDING_H
#include <stdint.h>

// The highest binding the constant stream may take: 16 where the driver allows more than 16 bindings (or force16,
// LARECOMP_VK_ZERO_BINDING=16: binding 16 on any driver, as before), else the driver's last binding.
static inline uint32_t vk_zero_binding_max(uint32_t max_bindings, int force16) {
    if (force16 || max_bindings > 16) return 16;
    return max_bindings ? max_bindings - 1 : 15;
}

// The binding for the constant stream of a draw whose own streams are used (bit s, s < 16): max itself when it is 16,
// else the highest free binding at or below max; 16 (as before) when none is free.
static inline uint32_t vk_zero_slot(uint32_t used, uint32_t max) {
    if (max >= 16) return 16;
    for (int s = (int)max; s >= 0; s--)
        if (!(used >> s & 1)) return (uint32_t)s;
    return 16;
}
#endif
