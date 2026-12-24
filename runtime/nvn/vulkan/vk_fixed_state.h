// A draw's depth, stencil and rasterizer state. Vulkan 1.3 and extended dynamic state set it per draw (exec.c). Drivers
// without that (Android, below Vulkan 1.3) take it from the pipeline: PipeFx is what goes into the pipeline's key, and the
// calls that would set it do nothing (device.c compat_aliases). tools/test_vk_fixed_state.c checks this without a GPU.
// From mamcjr's LASRecompAndroid (MIT).
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

typedef struct {
    VkBool32 dt, dw, sten, pre, dbe;  // depth test / write, stencil test, primitive restart, depth bias
    VkCompareOp dop;
    uint32_t sface[2][7];  // front, back: fail, pass, depth fail, compare, compare mask, write mask, reference
    VkCullModeFlags cull;
    VkFrontFace ff;
    VkPrimitiveTopology topo;
    float db[3];  // depth bias: clamp, constant, slope
} DrawFx;

// What Vulkan 1.0 can't set per draw. The rest of DrawFx (stencil masks and reference, the bias's values) it can.
typedef struct {
    uint8_t on;  // 0: set per draw, and everything here stays 0 (the keys are the same as without this struct)
    uint8_t dt, dw, dop, sten, cull, ff, topo, pre, dbe;
    uint8_t sop[2][4];  // front, back: fail, pass, depth fail, compare
} PipeFx;

static inline PipeFx pipe_fx(const DrawFx *x) {
    PipeFx k;
    memset(&k, 0, sizeof k);
    k.on = 1;
    k.dt = x->dt != 0, k.sten = x->sten != 0, k.pre = x->pre != 0, k.dbe = x->dbe != 0;
    k.cull = (uint8_t)x->cull, k.ff = (uint8_t)x->ff, k.topo = (uint8_t)x->topo;
    if (x->dt) k.dw = x->dw != 0, k.dop = (uint8_t)x->dop;  // (off: neither counts, so they don't make another pipeline)
    if (x->sten)
        for (int f = 0; f < 2; f++)
            for (int i = 0; i < 4; i++) k.sop[f][i] = (uint8_t)x->sface[f][i];
    return k;
}

static inline void pipe_fx_apply(const PipeFx *k, VkPipelineInputAssemblyStateCreateInfo *ia, VkPipelineRasterizationStateCreateInfo *rs,
                                 VkPipelineDepthStencilStateCreateInfo *ds) {
    if (!k->on) return;
    ia->topology = (VkPrimitiveTopology)k->topo;
    ia->primitiveRestartEnable = k->pre;
    rs->cullMode = k->cull;
    rs->frontFace = (VkFrontFace)k->ff;
    rs->depthBiasEnable = k->dbe;
    ds->depthTestEnable = k->dt;
    ds->depthWriteEnable = k->dw;
    ds->depthCompareOp = (VkCompareOp)k->dop;
    ds->stencilTestEnable = k->sten;
    VkStencilOpState *s[2] = {&ds->front, &ds->back};
    for (int f = 0; f < 2; f++) {
        s[f]->failOp = (VkStencilOp)k->sop[f][0];
        s[f]->passOp = (VkStencilOp)k->sop[f][1];
        s[f]->depthFailOp = (VkStencilOp)k->sop[f][2];
        s[f]->compareOp = (VkCompareOp)k->sop[f][3];
    }
}

// The per-draw calls without extended dynamic state: the pipeline has the state
static inline VKAPI_ATTR void VKAPI_CALL fx_cull(VkCommandBuffer cb, VkCullModeFlags v) { (void)cb, (void)v; }
static inline VKAPI_ATTR void VKAPI_CALL fx_front(VkCommandBuffer cb, VkFrontFace v) { (void)cb, (void)v; }
static inline VKAPI_ATTR void VKAPI_CALL fx_topology(VkCommandBuffer cb, VkPrimitiveTopology v) { (void)cb, (void)v; }
static inline VKAPI_ATTR void VKAPI_CALL fx_enable(VkCommandBuffer cb, VkBool32 v) { (void)cb, (void)v; }
static inline VKAPI_ATTR void VKAPI_CALL fx_compare(VkCommandBuffer cb, VkCompareOp v) { (void)cb, (void)v; }
static inline VKAPI_ATTR void VKAPI_CALL fx_stencil_op(VkCommandBuffer cb, VkStencilFaceFlags f, VkStencilOp fail,
                                                       VkStencilOp pass, VkStencilOp dfail, VkCompareOp cmp) {
    (void)cb, (void)f, (void)fail, (void)pass, (void)dfail, (void)cmp;
}
