// The constant stream of unbound vertex attributes: which binding it takes (runtime/nvn/vulkan/vk_zero_binding.h), and
// exec.c's pipe_key_fill step that moves it there (mirrored by move() below), without a GPU.
//   on a host:
//   cc -std=gnu11 -Wall -Wextra -Iruntime/nvn/vulkan tools/test_vk_zero_binding.c -o test_vk_zero_binding && ./test_vk_zero_binding
#include <stdio.h>
#include <stdint.h>
#include "../runtime/nvn/vulkan/vk_zero_binding.h"

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// pipe_key_fill's step: streams used (bit 16 the constant stream), attributes' bindings; returns the binding
// the stream took plus 1 (0 when it stays at 16)
static uint32_t move(uint32_t *used, uint32_t bind[32], uint32_t mask, uint32_t max) {
    if (!(*used >> 16 & 1)) return 0;
    uint32_t zb = vk_zero_slot(*used & ~(1u << 16), max);
    if (zb >= 16) return 0;
    for (int i = 0; i < 32; i++)
        if ((mask >> i & 1) && bind[i] == 16) bind[i] = zb;
    *used = (*used & ~(1u << 16)) | 1u << zb;
    return zb + 1;
}

int main(void) {
    // the limit
    CHECK(vk_zero_binding_max(32, 0) == 16, "32 bindings: 16");
    CHECK(vk_zero_binding_max(17, 0) == 16, "17 bindings: 16");
    CHECK(vk_zero_binding_max(16, 0) == 15, "16 bindings: 15");
    CHECK(vk_zero_binding_max(16, 1) == 16, "forced: 16");
    CHECK(vk_zero_binding_max(32, 1) == 16, "forced, 32: 16");
    CHECK(vk_zero_binding_max(0, 0) == 15, "unknown: 15");
    // the slot
    CHECK(vk_zero_slot(0x7, 16) == 16, "max 16: 16");
    CHECK(vk_zero_slot(0x7, 15) == 15, "streams 0-2: 15");
    CHECK(vk_zero_slot(0, 15) == 15, "no streams: 15");
    CHECK(vk_zero_slot(1u << 15, 15) == 14, "15 taken: 14");
    CHECK(vk_zero_slot(0xC000, 15) == 13, "14, 15 taken: 13");
    CHECK(vk_zero_slot(0xFFFF, 15) == 16, "all taken: 16");
    CHECK(vk_zero_slot(0x7FFF, 15) == 15, "0-14 taken: 15");
    CHECK(vk_zero_slot(0xFFFE, 15) == 0, "only 0 free: 0");
    CHECK(vk_zero_slot(0x3, 7) == 7, "max 7: 7");
    for (uint32_t used = 0; used < 0x10000; used += 0x111) {  // never a used one, never above max
        uint32_t z = vk_zero_slot(used, 15);
        CHECK(z == 16 || (!(used >> z & 1) && z <= 15), "slot %u for streams %#x", z, used);
    }
    // the key step: a skinned part (streams 0, 1; a9 unbound)
    uint32_t bind[32] = {0}, used = 0x3 | 1u << 16, mask = 0x347;
    bind[1] = bind[2] = bind[8] = 1; bind[9] = 16;
    uint32_t m = move(&used, bind, mask, vk_zero_binding_max(16, 0));
    CHECK(m == 16 && bind[9] == 15 && used == (0x3u | 1u << 15), "skinned part: binding 15 (marker %u, a9 %u, used %#x)", m, bind[9], used);
    CHECK(bind[0] == 0 && bind[1] == 1 && bind[6] == 0 && bind[8] == 1, "the other attributes kept their streams");
    used = 0x3 | 1u << 16; bind[9] = 16;
    m = move(&used, bind, mask, vk_zero_binding_max(32, 0));
    CHECK(m == 0 && bind[9] == 16 && used == (0x3u | 1u << 16), "32 bindings: stays at 16");
    used = 0x3; m = move(&used, bind, 0x7, 15);
    CHECK(m == 0 && used == 0x3, "no unbound attribute: nothing moves");
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
