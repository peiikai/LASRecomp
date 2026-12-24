// A draw's depth, stencil and rasterizer state in its pipeline, for drivers without extended dynamic state
// (runtime/nvn/vulkan/vk_fixed_state.h), without a GPU.
// clang -std=gnu11 -O1 tools/test_vk_fixed_state.c -o build/test-vk-fixed-state && build/test-vk-fixed-state   (needs the Vulkan headers)
#include <stdio.h>
#include <vulkan/vulkan_core.h>
#include "../runtime/nvn/vulkan/vk_fixed_state.h"

static int checks, failed;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("FAILED line %d: %s\n", __LINE__, #c); } } while (0)

static DrawFx sample(void) {
    return (DrawFx){.dt = 1, .dw = 1, .sten = 1, .pre = 1, .dbe = 1, .dop = VK_COMPARE_OP_GREATER_OR_EQUAL,
                    .sface = {{VK_STENCIL_OP_ZERO, VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_INVERT, VK_COMPARE_OP_LESS, 0x11, 0x22, 0x33},
                              {VK_STENCIL_OP_DECREMENT_AND_WRAP, VK_STENCIL_OP_INCREMENT_AND_CLAMP, VK_STENCIL_OP_KEEP,
                               VK_COMPARE_OP_ALWAYS, 0x44, 0x55, 0x66}},
                    .cull = VK_CULL_MODE_BACK_BIT, .ff = VK_FRONT_FACE_CLOCKWISE, .topo = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
                    .db = {0.5f, 2, 3}};
}
static bool same(const DrawFx *a, const DrawFx *b) {
    PipeFx x = pipe_fx(a), y = pipe_fx(b);
    return !memcmp(&x, &y, sizeof x);
}

int main(void) {
    VkPipelineInputAssemblyStateCreateInfo ia = {.topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST};
    VkPipelineRasterizationStateCreateInfo rs = {.polygonMode = VK_POLYGON_MODE_LINE, .depthClampEnable = VK_TRUE, .lineWidth = 1};
    VkPipelineDepthStencilStateCreateInfo ds = {0};
    // set per draw: nothing in the key, nothing changed in the pipeline
    PipeFx off = {0};
    pipe_fx_apply(&off, &ia, &rs, &ds);
    CHECK(ia.topology == VK_PRIMITIVE_TOPOLOGY_LINE_LIST && !rs.cullMode && !ds.depthTestEnable && !ds.stencilTestEnable);
    // every state reaches the pipeline, in its own field
    DrawFx d = sample();
    PipeFx k = pipe_fx(&d);
    CHECK(k.on);
    pipe_fx_apply(&k, &ia, &rs, &ds);
    CHECK(ia.topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP && ia.primitiveRestartEnable);
    CHECK(rs.cullMode == VK_CULL_MODE_BACK_BIT && rs.frontFace == VK_FRONT_FACE_CLOCKWISE && rs.depthBiasEnable);
    CHECK(rs.polygonMode == VK_POLYGON_MODE_LINE && rs.depthClampEnable && rs.lineWidth == 1);  // (not its own: kept)
    CHECK(ds.depthTestEnable && ds.depthWriteEnable && ds.depthCompareOp == VK_COMPARE_OP_GREATER_OR_EQUAL && ds.stencilTestEnable);
    const VkStencilOpState *s[2] = {&ds.front, &ds.back};
    for (int f = 0; f < 2; f++) {
        CHECK(s[f]->failOp == (VkStencilOp)d.sface[f][0] && s[f]->passOp == (VkStencilOp)d.sface[f][1]);
        CHECK(s[f]->depthFailOp == (VkStencilOp)d.sface[f][2] && s[f]->compareOp == (VkCompareOp)d.sface[f][3]);
    }
    // a draw that differs in one of them needs another pipeline
    DrawFx o;
#define DIFFERS(...) do { o = sample(); __VA_ARGS__; CHECK(!same(&d, &o)); } while (0)
    DIFFERS(o.dt = 0);
    DIFFERS(o.dw = 0);
    DIFFERS(o.sten = 0);
    DIFFERS(o.pre = 0);
    DIFFERS(o.dbe = 0);
    DIFFERS(o.dop = VK_COMPARE_OP_EQUAL);
    DIFFERS(o.cull = VK_CULL_MODE_FRONT_BIT);
    DIFFERS(o.ff = VK_FRONT_FACE_COUNTER_CLOCKWISE);
    DIFFERS(o.topo = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    for (int f = 0; f < 2; f++)
        for (int i = 0; i < 4; i++) DIFFERS(o.sface[f][i] ^= 1);
    // what Vulkan 1.0 sets per draw doesn't: stencil masks and reference, the bias's values
#define SAME(...) do { o = sample(); __VA_ARGS__; CHECK(same(&d, &o)); } while (0)
    for (int f = 0; f < 2; f++)
        for (int i = 4; i < 7; i++) SAME(o.sface[f][i] ^= 1);
    SAME(o.db[0] = 9, o.db[1] = 9, o.db[2] = 9);
    // nor does what a disabled test ignores
    DrawFx a = sample(), b = sample();
    a.sten = b.sten = 0, b.sface[0][0] ^= 1;
    CHECK(same(&a, &b));
    a = sample(), b = sample();
    a.dt = b.dt = 0, b.dop = VK_COMPARE_OP_NEVER, b.dw = 0;
    CHECK(same(&a, &b));
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
